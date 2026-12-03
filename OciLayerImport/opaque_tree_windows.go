//go:build windows

package main

import (
    "archive/tar"
    "crypto/sha256"
    "errors"
    "io"
    "path"
    "sort"
    "strings"

    "golang.org/x/sys/windows"
)

const opaqueTreeEntries = 262144
const opaqueTreeNames = 64 << 20
const opaqueStreamBytes int64 = (1 << 40) + (1 << 30)
const opaqueMarker = ".wh..wh..opq"

// These structures contain metadata only. The owner supplies streams produced
// through the official exporter under its protected-temporary/lifecycle lease.
// No host path is walked, opened, deleted, or inferred by this planner.
type opaqueNode struct { name string; directory bool }
type opaqueTree struct { nodes map[string]opaqueNode; layers int }
type opaqueInventory struct {
    added map[string]opaqueNode
    deleted map[string]string
    opaque map[string]string
    links map[string]string
    names int
    digest [32]byte
}
type opaquePlan struct { tombstones []string; source *opaqueInventory }
type opaqueBoundedWriter struct { output io.Writer; remaining int64 }
func (writer *opaqueBoundedWriter) Write(data []byte) (int,error) {
    if int64(len(data))>writer.remaining{return 0,errors.New("opaque output stream limit exceeded")}
    written,err:=writer.output.Write(data);writer.remaining-=int64(written)
    if err==nil&&written!=len(data){err=io.ErrShortWrite};return written,err
}

func newOpaqueTree() *opaqueTree { return &opaqueTree{nodes:make(map[string]opaqueNode)} }

// Windows has more aliases than OCI. Restrict the translation to unambiguous
// ASCII Win32 paths; unsupported names fail before any importer is invoked.
// Supporting other ordinal case mappings needs a separately verified comparer.
func opaquePath(name string, directory bool) (string,error) {
    if directory { name=strings.TrimSuffix(name,"/") }
    if name==""||len(name)>32760||strings.ContainsAny(name,"\\:\x00")||strings.HasPrefix(name,"/")||path.Clean(name)!=name {
        return "",windows.ERROR_NOT_SUPPORTED
    }
    for _,part:=range strings.Split(name,"/") {
        if part==""||part=="."||part==".."||strings.HasSuffix(part,".")||strings.HasSuffix(part," ") { return "",windows.ERROR_NOT_SUPPORTED }
        for _,c:=range part { if c<32||c>126||strings.ContainsRune("<>\"|?*",c) { return "",windows.ERROR_NOT_SUPPORTED } }
        base:=strings.ToUpper(strings.SplitN(part,".",2)[0])
        if base=="CON"||base=="PRN"||base=="AUX"||base=="NUL"||base=="CONIN$"||base=="CONOUT$"||
            (len(base)==4&&(strings.HasPrefix(base,"COM")||strings.HasPrefix(base,"LPT"))&&base[3]>='0'&&base[3]<='9') {
            return "",windows.ERROR_NOT_SUPPORTED
        }
    }
    if strings.Count(name,"/")>255 { return "",windows.ERROR_NOT_SUPPORTED }
    return name,nil
}

func opaqueBelow(name,root string) bool { return root==""||strings.HasPrefix(name,root+"/") }

func opaqueCovered(name string, roots map[string]string, self bool) bool {
    if _,ok:=roots[""];ok{return true}
    if !self{name=path.Dir(name)}
    for name!="." {if _,ok:=roots[name];ok{return true};name=path.Dir(name)}
    return false
}

// scanOpaqueInventory treats contiguous ADS entries as payload of their
// preceding primary entry, matching go-winio/backuptar. They are never turned
// into separate filesystem tombstones. Their exact original headers survive.
func scanOpaqueInventory(reader io.Reader) (*opaqueInventory,error) {
    inventory:=&opaqueInventory{added:make(map[string]opaqueNode),deleted:make(map[string]string),opaque:make(map[string]string),links:make(map[string]string)}
    digest:=sha256.New()
    bounded:=&io.LimitedReader{R:io.TeeReader(reader,digest),N:opaqueStreamBytes+1}
    input:=tar.NewReader(bounded)
    seen:=make(map[string]string)
    unresolvedLinkTargets:=make(map[string]bool)
    primary:=""; primaryAcceptsADS:=false
    var content int64
    for entries:=0;;entries++ {
        hdr,err:=input.Next()
        if errors.Is(err,io.EOF) { break };if err!=nil { return nil,err }
        if entries>=opaqueTreeEntries||bounded.N<=0 { return nil,errors.New("opaque archive entry or stream limit exceeded") }
        if hdr.Size<0||hdr.Size>(1<<40)-content { return nil,errors.New("opaque archive content limit exceeded") };content+=hdr.Size
        inventory.names+=len(hdr.Name)+len(hdr.Linkname)
        if inventory.names>opaqueTreeNames { return nil,errors.New("opaque archive name limit exceeded") }
        name:=hdr.Name
        if index:=strings.IndexByte(name,':');index>=0 {
            // The official backup stream parser accepts ADS only immediately
            // after the corresponding primary file/directory, using exact case.
            if !primaryAcceptsADS||index!=len(primary)||name[:index]!=primary||hdr.Typeflag!=tar.TypeReg { return nil,windows.ERROR_NOT_SUPPORTED }
            stream:=name[index+1:]
            if _,err=opaquePath(stream,false);err!=nil||strings.Contains(stream,"/") { return nil,windows.ERROR_NOT_SUPPORTED }
            key:=strings.ToLower(name)
            if _,exists:=seen[key];exists { return nil,errors.New("duplicate or case-colliding ADS entry") };seen[key]=name
            continue
        }
        primary="";primaryAcceptsADS=false
        isDirectory:=hdr.Typeflag==tar.TypeDir
        name,err=opaquePath(name,isDirectory);if err!=nil{return nil,err}
        key:=strings.ToLower(name)
        if _,exists:=seen[key];exists { return nil,errors.New("duplicate or case-colliding archive entry") };seen[key]=name
        base:=path.Base(name)
        if strings.EqualFold(base,opaqueMarker) {
            if base!=opaqueMarker||hdr.Size!=0||(hdr.Typeflag!=tar.TypeReg&&hdr.Typeflag!=tar.TypeRegA) { return nil,windows.ERROR_NOT_SUPPORTED }
            root:=path.Dir(name);if root=="."{root=""}
            inventory.opaque[strings.ToLower(root)]=root
            continue
        }
        if strings.HasPrefix(strings.ToLower(base),".wh.") {
            if !strings.HasPrefix(base,".wh.")||hdr.Size!=0||(hdr.Typeflag!=tar.TypeReg&&hdr.Typeflag!=tar.TypeRegA) { return nil,windows.ERROR_NOT_SUPPORTED }
            target:=strings.TrimPrefix(base,".wh.")
            if target==""||strings.HasPrefix(strings.ToLower(target),".wh.") { return nil,windows.ERROR_NOT_SUPPORTED }
            target=path.Join(path.Dir(name),target)
            if _,err=opaquePath(target,false);err!=nil{return nil,err}
            inventory.deleted[strings.ToLower(target)]=target
            continue
        }
        switch hdr.Typeflag {
        case tar.TypeDir,tar.TypeReg,tar.TypeRegA,tar.TypeSymlink,tar.TypeLink:
        default:return nil,windows.ERROR_NOT_SUPPORTED
        }
        if hdr.Typeflag==tar.TypeLink {
            target,err:=opaquePath(hdr.Linkname,false);if err!=nil{return nil,err}
            inventory.links[key]=target
            if _,alreadyAdded:=inventory.added[strings.ToLower(target)];!alreadyAdded {
                unresolvedLinkTargets[strings.ToLower(target)]=true
            }
        }
        inventory.added[key]=opaqueNode{name:name,directory:isDirectory}
        primary=hdr.Name;primaryAcceptsADS=hdr.Typeflag==tar.TypeReg||hdr.Typeflag==tar.TypeRegA||isDirectory
    }
    if bounded.N<=0{return nil,errors.New("opaque archive stream limit exceeded")}
    copy(inventory.digest[:],digest.Sum(nil))
    // Any needed implicit directories are part of this layer's additions. A
    // non-directory entry cannot also be an ancestor, regardless of TAR order.
    for _,node:=range inventory.added {
        for dir:=path.Dir(node.name);dir!=".";dir=path.Dir(dir) {
            key:=strings.ToLower(dir)
            if previous,exists:=inventory.added[key];exists {
                if !previous.directory||previous.name!=dir{return nil,errors.New("conflicting archive ancestor")}
            } else {
                if len(inventory.added)>=opaqueTreeEntries{return nil,errors.New("opaque effective tree limit exceeded")}
                inventory.names+=len(dir);if inventory.names>opaqueTreeNames{return nil,errors.New("opaque effective name limit exceeded")}
                inventory.added[key]=opaqueNode{name:dir,directory:true}
            }
        }
    }
    // The pinned writer removes tombstones on Close. Reject a conflicting
    // whiteout rather than allow it to erase a same-layer recreated subtree.
    for name:=range inventory.added {if opaqueCovered(name,inventory.deleted,true){return nil,windows.ERROR_NOT_SUPPORTED}}
    // AddLink consults current-layer files only if already added, otherwise it
    // may bind the old parent file. A later replacement must never silently
    // change the intended link target. Reject forward references/cycles;
    // unchanged targets that exist exclusively in parents remain admissible.
    for target:=range unresolvedLinkTargets {
        if _,addedInThisLayer:=inventory.added[target];addedInThisLayer{return nil,windows.ERROR_NOT_SUPPORTED}
    }
    return inventory,nil
}

func (tree *opaqueTree) addParent(reader io.Reader) error {
    if tree.layers>=128{return errors.New("opaque parent limit exceeded")}
    inventory,err:=scanOpaqueInventory(reader);if err!=nil{return err}
    next,err:=tree.apply(inventory);if err!=nil{return err}
    tree.nodes=next;tree.layers++;return nil
}

func (tree *opaqueTree) apply(inventory *opaqueInventory) (map[string]opaqueNode,error) {
    // Marker paths are not additions, but their Windows case aliases must be
    // checked against both inventories just like normal TAR entry paths.
    for _,markers:=range []map[string]string{inventory.opaque,inventory.deleted} {
        for _,spelling:=range markers {
            for ancestor:=spelling;ancestor!=""&&ancestor!=".";ancestor=path.Dir(ancestor) {
                key:=strings.ToLower(ancestor)
                if node,ok:=inventory.added[key];ok&&node.name!=ancestor{return nil,errors.New("marker/current case collision")}
                if node,ok:=tree.nodes[key];ok&&node.name!=ancestor{return nil,errors.New("marker/parent case collision")}
            }
        }
    }
    if tree.layers>0 {
        // The official base reader enumerates Files only and skips its
        // $Recycle.Bin subtree. Its inventory cannot prove opacity elsewhere.
        for root:=range inventory.opaque {
            if !strings.HasPrefix(root,"files/")||root=="files/$recycle.bin"||strings.HasPrefix(root,"files/$recycle.bin/") {
                return nil,windows.ERROR_NOT_SUPPORTED
            }
            for ancestor:=root;ancestor!=".";ancestor=path.Dir(ancestor) {
                if node,exists:=tree.nodes[ancestor];exists&&!node.directory{return nil,windows.ERROR_NOT_SUPPORTED}
            }
        }
    }
    next:=make(map[string]opaqueNode,len(tree.nodes)+len(inventory.added))
    for name,node:=range tree.nodes {next[name]=node}
    for name:=range next {
        remove:=opaqueCovered(name,inventory.deleted,true)||opaqueCovered(name,inventory.opaque,false)
        // Replacing an inherited directory by a file also hides descendants.
        for ancestor:=path.Dir(name);!remove&&ancestor!=".";ancestor=path.Dir(ancestor) {
            if added,ok:=inventory.added[ancestor];ok&&!added.directory{remove=true}
        }
        if remove {delete(next,name)}
    }
    for name,node:=range inventory.added {
        if previous,exists:=next[name];exists&&previous.name!=node.name{return nil,errors.New("parent/current case collision")}
        next[name]=node
    }
    names:=0
    for _,node:=range next {names+=len(node.name)}
    if len(next)>opaqueTreeEntries||names>opaqueTreeNames{return nil,errors.New("opaque effective tree limit exceeded")}
    for _,target:=range inventory.links {
        node,exists:=next[strings.ToLower(target)]
        if !exists||node.directory||node.name!=target{return nil,windows.ERROR_NOT_SUPPORTED}
    }
    return next,nil
}

func (tree *opaqueTree) plan(reader io.Reader) (*opaquePlan,error) {
    inventory,err:=scanOpaqueInventory(reader);if err!=nil{return nil,err}
    if len(inventory.opaque)!=0 {
        // Tombstones below an inherited directory cannot safely be emitted if
        // this layer replaces that directory with a file (or the reverse).
        // Leave replacement semantics unsupported until the official writer's
        // tombstone/Add ordering has been independently established.
        for name,current:=range inventory.added {
            if inherited,exists:=tree.nodes[name];exists&&inherited.directory!=current.directory {
                return nil,windows.ERROR_NOT_SUPPORTED
            }
        }
    }
    if _,err=tree.apply(inventory);err!=nil{return nil,err}
    candidates:=make(map[string]string)
    for name,node:=range tree.nodes {
        hidden:=opaqueCovered(name,inventory.opaque,false)
        if !hidden {continue}
        if current,exists:=inventory.added[name];exists {
            if current.name!=node.name{return nil,errors.New("opaque current/parent case collision")}
            continue
        }
        // Existing explicit whiteouts already cover their whole subtree.
        covered:=opaqueCovered(name,inventory.deleted,true)
        if !covered {candidates[name]=node.name}
    }
    names:=make([]string,0,len(candidates))
    for name:=range candidates {names=append(names,name)};sort.Strings(names)
    plan:=&opaquePlan{source:inventory}
    selected:=make(map[string]bool)
    for _,name:=range names {
        covered:=false
        for ancestor:=path.Dir(name);ancestor!=".";ancestor=path.Dir(ancestor){if selected[ancestor]{covered=true;break}}
        if !covered {selected[name]=true;plan.tombstones=append(plan.tombstones,candidates[name])}
    }
    return plan,nil
}

func (plan *opaquePlan) hasOpaque() bool { return len(plan.source.opaque)!=0 }

// transform must finish into the owner's protected spool before native import.
// The reader is the same pinned source used for plan. It preserves original
// entry order, metadata, hardlinks and contiguous ADS blocks; only opaque
// marker entries disappear. Synthetic ordinary whiteouts precede source data.
func (plan *opaquePlan) transform(reader io.Reader, output io.Writer) error {
    boundedOutput:=&opaqueBoundedWriter{output:output,remaining:opaqueStreamBytes}
    writer:=tar.NewWriter(boundedOutput)
    for _,target:=range plan.tombstones {
        name:=path.Join(path.Dir(target),".wh."+path.Base(target))
        if err:=writer.WriteHeader(&tar.Header{Name:name,Typeflag:tar.TypeReg,Mode:0600});err!=nil{return err}
    }
    digest:=sha256.New()
    bounded:=&io.LimitedReader{R:io.TeeReader(reader,digest),N:opaqueStreamBytes+1}
    input:=tar.NewReader(bounded)
    var content int64
    for entries:=0;;entries++ {
        hdr,err:=input.Next();if errors.Is(err,io.EOF){break};if err!=nil{return err}
        if entries>=opaqueTreeEntries||bounded.N<=0{return errors.New("opaque transform stream limit exceeded")}
        if hdr.Size<0||hdr.Size>(1<<40)-content{return errors.New("opaque transform content limit exceeded")};content+=hdr.Size
        if path.Base(hdr.Name)==opaqueMarker {continue}
        if err=writer.WriteHeader(hdr);err!=nil{return err}
        if _,err=io.CopyN(writer,input,hdr.Size);err!=nil{return err}
    }
    if bounded.N<=0{return errors.New("opaque transform stream limit exceeded")}
    var observed [32]byte;copy(observed[:],digest.Sum(nil))
    if observed!=plan.source.digest{return errors.New("opaque source changed between scan and transform")}
    return writer.Close()
}
