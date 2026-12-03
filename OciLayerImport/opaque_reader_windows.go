//go:build windows

package main

import (
    "archive/tar"
    "bytes"
    "errors"
    "io"
    "os"
    "path"
    "path/filepath"
    "strings"

    "github.com/Microsoft/hcsshim"
    "golang.org/x/sys/windows"
)

// This adapter deliberately uses public LayerReader, not ExportLayerToTar:
// the latter activates/prepares parent layers and ignores deactivation errors.
// Delta LayerReader still performs native ExportLayer to its process temp path;
// admission therefore requires a durable parent lease and protected workspace.
func parentOpaqueMetadata(parent string, ancestors []string) (_ []byte, result error) {
    reader,err:=hcsshim.NewLayerReader(hcsshim.DriverInfo{HomeDir:filepath.Dir(parent)},filepath.Base(parent),ancestors)
    if err!=nil{return nil,err}
    defer func(){if err:=reader.Close();result==nil{result=err}}()
    var data bytes.Buffer
    output:=tar.NewWriter(&data)
    var total int64
    for entries:=0;;entries++ {
        name,size,info,err:=reader.Next()
        if errors.Is(err,io.EOF){break};if err!=nil{return nil,err}
        if entries>=1048576||size<0||size>(1<<40)-total{return nil,errors.New("parent inventory limit exceeded")};total+=size
        name=strings.ReplaceAll(name,"\\","/")
        header:=&tar.Header{Name:name,Mode:0600,Typeflag:tar.TypeReg}
        if info==nil {
            header.Name=path.Join(path.Dir(name),".wh."+path.Base(name))
        } else if info.FileAttributes&windows.FILE_ATTRIBUTE_REPARSE_POINT!=0 {
            header.Typeflag=tar.TypeSymlink
        } else if info.FileAttributes&windows.FILE_ATTRIBUTE_DIRECTORY!=0 {
            header.Typeflag=tar.TypeDir;header.Mode=0700
        }
        // Only names/types are consumed by the effective-tree planner; no
        // backup stream bytes, security descriptors or link contents are copied.
        if err=output.WriteHeader(header);err!=nil{return nil,err}
        if data.Len()>64<<20{return nil,errors.New("parent inventory metadata limit exceeded")}
    }
    if err=output.Close();err!=nil{return nil,err}
    return data.Bytes(),nil
}

func validateOpaqueCapabilities(req request, requestHandle uint64) error {
    present:=req.OpaqueWorkspace.Handle!=0||req.OpaqueLeaseHandle!=0||req.OpaqueLeaseIdentity!=""||req.OpaqueWorkspace.Path!=""||req.OpaqueWorkspace.Identity!=""
    if !present{return nil}
    if !validCapabilityHandle(req.OpaqueLeaseHandle)||req.OpaqueLeaseIdentity==""{return errors.New("missing opaque lifecycle lease")}
    seen:=map[uint64]bool{requestHandle:true,req.SourceHandle:true,req.ReceiptHandle:true,req.Root.Handle:true}
    for _,parent:=range req.Parents{seen[parent.Handle]=true}
    for _,handle:=range []uint64{req.OpaqueWorkspace.Handle,req.OpaqueLeaseHandle}{
        if !validCapabilityHandle(handle)||seen[handle]{return errors.New("aliased opaque capability")};seen[handle]=true
    }
    if err:=verifyDirectory(req.OpaqueWorkspace);err!=nil{return err}
    if err:=verifyRegularCapability(req.OpaqueLeaseHandle,windows.FILE_READ_DATA);err!=nil{return err}
    observed,err:=identity(windows.Handle(req.OpaqueLeaseHandle));if err!=nil||observed!=req.OpaqueLeaseIdentity{return errors.New("opaque lease identity mismatch")}
    if !filepath.IsAbs(req.OpaqueWorkspace.Path)||filepath.Clean(req.OpaqueWorkspace.Path)!=req.OpaqueWorkspace.Path{return errors.New("invalid opaque workspace path")}
    return nil
}

// All process temp names used inside the pinned official reader must resolve
// under the inherited protected workspace. Do not trust the launch environment.
func bindOpaqueTemp(req request) error {
    if req.OpaqueWorkspace.Handle==0||req.OpaqueLeaseHandle==0{return windows.ERROR_NOT_SUPPORTED}
    if err:=verifyDirectory(req.OpaqueWorkspace);err!=nil{return err}
    for _,key:=range []string{"TMP","TEMP","TMPDIR","SystemTemp"}{if err:=os.Setenv(key,req.OpaqueWorkspace.Path);err!=nil{return err}}
    if !strings.EqualFold(filepath.Clean(os.TempDir()),filepath.Clean(req.OpaqueWorkspace.Path)){return windows.ERROR_NOT_SUPPORTED}
    return nil
}

// The resulting stream is private and retained on failure. The outer broker
// owns workspace cleanup only after terminal receipt/lease reconciliation.
func prepareOpaqueArchive(req request, source *os.File) (_ *os.File,result error) {
    if err:=bindOpaqueTemp(req);err!=nil{return nil,err}
    tree:=newOpaqueTree()
    ancestors:=make([]string,0,len(req.Parents))
    for _,parent:=range req.Parents {
        if err:=verifyDirectory(parent);err!=nil{return nil,err}
        metadata,err:=parentOpaqueMetadata(parent.Path,ancestors);if err!=nil{return nil,err}
        if err=tree.addParent(bytes.NewReader(metadata));err!=nil{return nil,err}
        ancestors=append(ancestors,parent.Path)
        if err=verifyDirectory(parent);err!=nil{return nil,err}
    }
    input,closer,err:=archiveReader(source);if err!=nil{return nil,err}
    plan,planErr:=tree.plan(input)
    if closer!=nil{if err=closer.Close();planErr==nil{planErr=err}}
    if planErr!=nil{return nil,planErr}
    name,err:=windows.UTF16PtrFromString(filepath.Join(req.OpaqueWorkspace.Path,"opaque-expanded.tar"));if err!=nil{return nil,err}
    handle,err:=windows.CreateFile(name,windows.GENERIC_READ|windows.GENERIC_WRITE,windows.FILE_SHARE_READ,nil,windows.CREATE_NEW,windows.FILE_ATTRIBUTE_NORMAL|windows.FILE_FLAG_OPEN_REPARSE_POINT,0)
    if err!=nil{return nil,err}
    file:=os.NewFile(uintptr(handle),"owned-opaque-tar");if file==nil{windows.CloseHandle(handle);return nil,errors.New("invalid opaque stream handle")}
    defer func(){if result!=nil{file.Close()}}()
    if err=verifyRegularCapability(uint64(handle),windows.FILE_READ_DATA|windows.FILE_WRITE_DATA);err!=nil{return nil,err}
    input,closer,err=archiveReader(source);if err!=nil{return nil,err}
    transformErr:=plan.transform(input,file)
    if closer!=nil{if err=closer.Close();transformErr==nil{transformErr=err}}
    if transformErr!=nil{return nil,transformErr}
    if err=file.Sync();err!=nil{return nil,err}
    if _,err=file.Seek(0,io.SeekStart);err!=nil{return nil,err}
    if err=verifyDirectory(req.OpaqueWorkspace);err!=nil{return nil,err}
    return file,nil
}

// A separate bounded read-only discovery pass preserves the ordinary import
// path and its accepted metadata when no opaque marker occurs.
func containsOpaqueArchive(source *os.File) (bool,error) {
    reader,closer,err:=archiveReader(source);if err!=nil{return false,err}
    if closer!=nil{defer closer.Close()}
    bounded:=&io.LimitedReader{R:reader,N:opaqueStreamBytes+1}
    input:=tar.NewReader(bounded)
    found:=false;var total int64
    for entries:=0;;entries++ {
        header,err:=input.Next();if errors.Is(err,io.EOF){break};if err!=nil{return false,err}
        if entries>=1048576||bounded.N<=0||header.Size<0||header.Size>(1<<40)-total{return false,errors.New("opaque discovery stream limit exceeded")};total+=header.Size
        name:=path.Clean(strings.ReplaceAll(header.Name,"\\","/"))
        if strings.EqualFold(path.Base(name),opaqueMarker){found=true}
    }
    if bounded.N<=0{return false,errors.New("opaque discovery stream limit exceeded")}
    return found,nil
}