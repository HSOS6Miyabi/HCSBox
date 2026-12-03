//go:build windows

// NanaBox.OciLayerImport is a packaged internal capability helper. It accepts
// only an inherited request handle; paths never come from CLI/RPC arguments.
package main

import (
    "archive/tar"
    "bufio"
    "compress/gzip"
    "context"
    "crypto/sha256"
    "encoding/hex"
    "encoding/json"
    "errors"
    "io"
    "os"
    "path"
    "path/filepath"
    "runtime/debug"
    "strconv"
    "strings"
    "syscall"
    "unsafe"

    winio "github.com/Microsoft/go-winio"
    "github.com/Microsoft/hcsshim/pkg/ociwclayer"
    "golang.org/x/sys/windows"
)

type directory struct {
    Path string
    Identity string
    Handle uint64
}
type request struct {
    Version uint32
    OperationId string
    LayerId string
    SourceHandle uint64
    SourceIdentity string
    SourceDigest string
    ReceiptHandle uint64
    ReceiptIdentity string
    Root directory
    Parents []directory
    OpaqueWorkspace directory
    OpaqueLeaseHandle uint64
    OpaqueLeaseIdentity string
}
type receipt struct {
    Version uint32
    LibraryVersion string
    OperationId string
    LayerId string
    DirectoryIdentity string
    SourceIdentity string
    SourceDigest string
    Success bool
    EffectsSubmitted bool
    ImportedBytes int64
    UtilityVMRequested bool
    UtilityVMProcessed bool
    UtilityVMTemplateIdentity string
    UtilityVMTemplateSize uint64
    UtilityVMTemplateDigest string
    HResult uint32
    ProcessId uint32
    ProcessCreationTime uint64
}
type idInfo struct { Volume uint64; File [16]byte }
func identity(handle windows.Handle) (string,error) {
    var value idInfo
    err := windows.GetFileInformationByHandleEx(handle, windows.FileIdInfo, (*byte)(unsafe.Pointer(&value)), uint32(unsafe.Sizeof(value)))
    if err != nil { return "",err }
    return strconv.FormatUint(value.Volume,10)+":"+hex.EncodeToString(value.File[:]),nil
}
func verifyDirectory(value directory) error {
    if value.Handle == 0 || value.Path == "" || value.Identity == "" { return errors.New("missing owned directory capability") }
    inherited := windows.Handle(value.Handle)
    observed,err := identity(inherited); if err != nil || observed != value.Identity { return errors.New("directory identity mismatch") }
    name,err := windows.UTF16PtrFromString(value.Path); if err != nil { return err }
    handle,err := windows.CreateFile(name, windows.FILE_READ_ATTRIBUTES, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE,
        nil, windows.OPEN_EXISTING, windows.FILE_FLAG_BACKUP_SEMANTICS|windows.FILE_FLAG_OPEN_REPARSE_POINT,0)
    if err != nil { return err }; defer windows.CloseHandle(handle)
    current,err := identity(handle); if err != nil || current != observed { return errors.New("directory path replaced") }
    var info windows.ByHandleFileInformation
    if err = windows.GetFileInformationByHandle(handle,&info); err != nil { return err }
    if info.FileAttributes&windows.FILE_ATTRIBUTE_DIRECTORY == 0 || info.FileAttributes&windows.FILE_ATTRIBUTE_REPARSE_POINT != 0 {
        return errors.New("directory is not an owned plain directory")
    }
    return nil
}
func archiveReader(source *os.File) (io.Reader,io.Closer,error) {
    if _,err := source.Seek(0,io.SeekStart); err != nil { return nil,nil,err }
    buffered := bufio.NewReader(source)
    magic,_ := buffered.Peek(2)
    if len(magic)==2 && magic[0]==0x1f && magic[1]==0x8b { r,err := gzip.NewReader(buffered); return r,r,err }
    return buffered,nil,nil
}
// This pass writes nothing. The official base writer uses the canonical
// UtilityVM/Files directory TAR entry to decide whether to postprocess UVM.
func inspectArchive(source *os.File, base bool, allowOpaque ...bool) (bool,error) {
    reader,closer,err := archiveReader(source); if err != nil { return false,err }
    if closer != nil { defer closer.Close() }
    input := tar.NewReader(reader); hasFiles,hasUVMData,hasUVMRoot := false,false,false; var total int64
    for entries:=0; ; entries++ {
        if entries>=1048576 { return false,errors.New("archive entry limit exceeded") }
        header,err := input.Next(); if errors.Is(err,io.EOF) { break }; if err != nil { return false,err }
        if header.Size<0 || header.Size>(1<<40)-total { return false,errors.New("archive content size limit exceeded") };total+=header.Size
        original := strings.ReplaceAll(header.Name,"\\","/")
        name := path.Clean(original)
        // hcsshim v0.13.0 treats every .wh. member as a single-path
        // tombstone. It cannot represent OCI opaque-directory semantics;
        // callers without a protected leased adapter must reject the marker.
        if strings.EqualFold(path.Base(name),ociwclayer.WhiteoutPrefix+".wh..opq") && (len(allowOpaque)==0||!allowOpaque[0]) {
            return false,windows.ERROR_NOT_SUPPORTED
        }
        if strings.EqualFold(name,"UtilityVM") {
            if original!="UtilityVM" || header.Typeflag!=tar.TypeDir{return false,errors.New("noncanonical UtilityVM directory")};hasUVMRoot=true
        }
        if strings.EqualFold(name,"UtilityVM/Files") {
            if original!="UtilityVM/Files" || header.Typeflag!=tar.TypeDir { return false,errors.New("noncanonical UtilityVM Files directory") }
            hasFiles=true
        }
        if strings.HasPrefix(strings.ToLower(name),"utilityvm/files/") { hasUVMData=true }
    }
    if base && hasUVMData && !hasFiles { return false,errors.New("UtilityVM data lacks canonical directory entry") }
    if base{return hasFiles,nil};return hasFiles||hasUVMData||hasUVMRoot,nil
}
func hresult(err error) uint32 {
    var value syscall.Errno
    if errors.As(err,&value) { code:=uint32(value); if code&0x80000000!=0 { return code }; return 0x80070000|(code&0xffff) }
    return 0x80004005
}
func utilityVMTemplate(root string) (string,error) {
    name,err:=windows.UTF16PtrFromString(filepath.Join(root,"UtilityVM","SystemTemplate.vhdx"));if err!=nil{return "",err}
    file,err:=windows.CreateFile(name,windows.FILE_READ_ATTRIBUTES,windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE,nil,
        windows.OPEN_EXISTING,windows.FILE_FLAG_OPEN_REPARSE_POINT,0)
    if err!=nil{return "",err};defer windows.CloseHandle(file)
    var info windows.ByHandleFileInformation
    if err=windows.GetFileInformationByHandle(file,&info);err!=nil{return "",err}
    if info.FileAttributes&(windows.FILE_ATTRIBUTE_DIRECTORY|windows.FILE_ATTRIBUTE_REPARSE_POINT)!=0{return "",errors.New("invalid UtilityVM template file")}
    return identity(file)
}
// Hash a single pinned regular file while denying writes and deletion.
func utilityVMTemplateEvidence(root string) (string,uint64,string,error) {
    name,err:=windows.UTF16PtrFromString(filepath.Join(root,"UtilityVM","SystemTemplate.vhdx"));if err!=nil{return "",0,"",err}
    handle,err:=windows.CreateFile(name,windows.GENERIC_READ,windows.FILE_SHARE_READ,nil,
        windows.OPEN_EXISTING,windows.FILE_FLAG_OPEN_REPARSE_POINT|windows.FILE_FLAG_SEQUENTIAL_SCAN,0)
    if err!=nil{return "",0,"",err}
    file:=os.NewFile(uintptr(handle),"owned-uvm-template");if file==nil{windows.CloseHandle(handle);return "",0,"",errors.New("invalid template handle")};defer file.Close()
    var info windows.ByHandleFileInformation
    if err=windows.GetFileInformationByHandle(handle,&info);err!=nil{return "",0,"",err}
    size:=uint64(info.FileSizeHigh)<<32|uint64(info.FileSizeLow)
    if info.FileAttributes&(windows.FILE_ATTRIBUTE_DIRECTORY|windows.FILE_ATTRIBUTE_REPARSE_POINT)!=0||info.NumberOfLinks!=1||size<1<<20||size>1<<40{return "",0,"",errors.New("invalid UtilityVM template file")}
    observed,err:=identity(handle);if err!=nil{return "",0,"",err}
    digest:=sha256.New();count,err:=io.Copy(digest,io.LimitReader(file,int64(size)+1));if err!=nil{return "",0,"",err}
    if uint64(count)!=size{return "",0,"",errors.New("UtilityVM template size changed")}
    return observed,size,hex.EncodeToString(digest.Sum(nil)),nil
}
func linkedLibraryVersion() string {
    info,ok:=debug.ReadBuildInfo();if !ok{return ""}
    for _,dependency:=range info.Deps {if dependency.Path=="github.com/Microsoft/hcsshim" {if dependency.Replace!=nil{return dependency.Replace.Version};return dependency.Version}}
    return ""
}
type importerEffects struct {
    VerifyDirectory func(directory) error
    SourceIdentity func(windows.Handle) (string,error)
    EnablePrivileges func() error
    ImportLayer func(context.Context,io.Reader,string,[]string) (int64,error)
    TemplateIdentity func(string) (string,error)
    TemplateEvidence func(string) (string,uint64,string,error)
    PrepareOpaque func(request,*os.File) (*os.File,error)
}
func nativeImporterEffects() importerEffects {
    return importerEffects{VerifyDirectory:verifyDirectory,SourceIdentity:identity,
        EnablePrivileges:func()error{return winio.EnableProcessPrivileges([]string{winio.SeBackupPrivilege,winio.SeRestorePrivilege})},
        ImportLayer:ociwclayer.ImportLayerFromTar,TemplateIdentity:utilityVMTemplate,TemplateEvidence:utilityVMTemplateEvidence,PrepareOpaque:prepareOpaqueArchive}
}
// Effects are injected by code, never by a request/environment switch. This is
// the actual production workflow seam for tests without privilege or HCS calls.
func execute(req request, result *receipt, effects importerEffects) error {
    if result.LibraryVersion!="v0.13.0" {return errors.New("unexpected linked OCI importer version")}
    if req.Version!=1 || req.OperationId=="" || req.LayerId=="" || len(req.Parents)>128 { return errors.New("invalid inherited request") }
    if err:=effects.VerifyDirectory(req.Root); err!=nil { return err }
    paths:=make([]string,0,len(req.Parents))
    for _,parent:=range req.Parents { if err:=effects.VerifyDirectory(parent);err!=nil{return err};paths=append(paths,parent.Path) }
    source:=os.NewFile(uintptr(req.SourceHandle),"owned-oci-source"); if source==nil{return errors.New("invalid source handle")};defer source.Close()
    observed,err:=effects.SourceIdentity(windows.Handle(req.SourceHandle));if err!=nil||observed!=req.SourceIdentity{return errors.New("source identity mismatch")}
    expected:=strings.TrimPrefix(req.SourceDigest,"sha256:")
    if len(expected)!=64||req.SourceDigest!="sha256:"+expected{return errors.New("invalid source digest")}
    digest:=sha256.New();if _,err=io.Copy(digest,source);err!=nil{return err}
    if hex.EncodeToString(digest.Sum(nil))!=expected{return errors.New("source digest mismatch")}
    opaque,err:=containsOpaqueArchive(source);if err!=nil{return err}
    result.UtilityVMRequested,err=inspectArchive(source,len(req.Parents)==0,req.OpaqueWorkspace.Handle!=0);if err!=nil{return err}
    if err=effects.EnablePrivileges();err!=nil{return err}
    var reader io.Reader
    if opaque {
        if effects.PrepareOpaque==nil{return windows.ERROR_NOT_SUPPORTED}
        result.EffectsSubmitted=true // Native parent export is an effect too.
        expanded,err:=effects.PrepareOpaque(req,source);if err!=nil{return err};defer expanded.Close()
        reader=expanded
    } else {
        input,closer,err:=archiveReader(source);if err!=nil{return err};if closer!=nil{defer closer.Close()}
        reader=input
    }
    result.EffectsSubmitted=true
    // This public Microsoft pipeline restores backup-stream security/links and
    // closes the base writer with ProcessBaseLayer followed by the required
    // ProcessUtilityVMImage(root/UtilityVM) when UtilityVM/Files was present.
    result.ImportedBytes,err=effects.ImportLayer(context.Background(),reader,req.Root.Path,paths)
    if err!=nil{return err}
    if err=effects.VerifyDirectory(req.Root);err!=nil{return err}
    for _,parent:=range req.Parents {if err=effects.VerifyDirectory(parent);err!=nil{return err}}
    if result.UtilityVMRequested {
        if effects.TemplateEvidence==nil{return errors.New("missing UtilityVM template content verifier")}
        result.UtilityVMTemplateIdentity,result.UtilityVMTemplateSize,result.UtilityVMTemplateDigest,err=effects.TemplateEvidence(req.Root.Path);if err!=nil{return err}
        result.UtilityVMProcessed=true
    }
    result.Success=true
    return nil
}
func run() int {
    if len(os.Args)!=3||os.Args[1]!="--inherited-request"{return 2}
    raw,err:=strconv.ParseUint(os.Args[2],10,64);if err!=nil||!validCapabilityHandle(raw){return 2}
    input:=os.NewFile(uintptr(raw),"owned-request");if input==nil{return 2};defer input.Close()
    req,err:=decodeStrictRequest(input);if err!=nil{return 2}
    if req.SourceHandle==raw||req.ReceiptHandle==raw||req.Root.Handle==raw{return 2}
    for _,parent:=range req.Parents{if parent.Handle==raw{return 2}}
    if err=validateRequestCapabilities(req);err!=nil{return 2}
    if err=validateOpaqueCapabilities(req,raw);err!=nil{return 2}
    output:=os.NewFile(uintptr(req.ReceiptHandle),"owned-receipt");if output==nil{return 2};defer output.Close()
    observed,err:=identity(windows.Handle(req.ReceiptHandle));if err!=nil||observed!=req.ReceiptIdentity{return 2}
    result:=receipt{Version:2,LibraryVersion:linkedLibraryVersion(),OperationId:req.OperationId,LayerId:req.LayerId,DirectoryIdentity:req.Root.Identity,SourceIdentity:req.SourceIdentity,SourceDigest:req.SourceDigest,ProcessId:uint32(os.Getpid())}
    var created,exited,kernel,user windows.Filetime
    if err=windows.GetProcessTimes(windows.CurrentProcess(),&created,&exited,&kernel,&user);err!=nil{return 2}
    result.ProcessCreationTime=uint64(created.HighDateTime)<<32|uint64(created.LowDateTime)
    if err=execute(req,&result,nativeImporterEffects());err!=nil{result.HResult=hresult(err)}
    encoded,err:=json.Marshal(result);if err!=nil||len(encoded)>4096{return 2}
    if err=output.Truncate(0);err!=nil{return 2};if _,err=output.Seek(0,io.SeekStart);err!=nil{return 2}
    if _,err=output.Write(append(encoded,'\n'));err!=nil{return 2};if err=output.Sync();err!=nil{return 2}
    if result.Success{return 0};return 1
}
func main(){ os.Exit(run()) }
