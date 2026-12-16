// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"errors"
	"io"
	"io/fs"
	"math"
	"os"
	"path"
	"runtime"
	"strings"
	"sync"
	"sync/atomic"
	"time"
	"unicode/utf8"

	"github.com/hugelgupf/p9/fsimpl/templatefs"
	"github.com/hugelgupf/p9/linux"
	"github.com/hugelgupf/p9/p9"
)

// The protocol implementation is supplied by p9. All local filesystem access
// stays in the guest and uses os.Root, including mutations and symlink checks.
// Peer names never become host-side paths or commands.
var nextIdentity atomic.Uint64

type export struct {
	root     *os.Root
	writable bool
	mu       sync.Mutex
	ids      map[string]uint64
}

func newExport(dir string, writable bool) (*export, error) {
	root, err := os.OpenRoot(dir)
	if err != nil {
		return nil, err
	}
	return &export{root: root, writable: writable, ids: make(map[string]uint64)}, nil
}
func (e *export) id(name string) (uint64, error) {
	e.mu.Lock()
	defer e.mu.Unlock()
	if id, ok := e.ids[name]; ok {
		return id, nil
	}
	if len(e.ids) >= 1000000 {
		return 0, linux.ENOSPC
	}
	id := nextIdentity.Add(1)
	e.ids[name] = id
	return id, nil
}
func nativeComponent(name string) bool {
	return name != "" && name != "." && name != ".." && len(name) <= 4096 &&
		!strings.ContainsAny(name, "/\x00") && (runtime.GOOS != "windows" || !strings.ContainsAny(name, "\\:"))
}

// Windows cannot represent every guest filename. Escape the incompatible bytes
// reversibly instead of dropping files or allowing two aliases for one name.
func wireName(name string) string {
	var out strings.Builder
	valid := utf8.ValidString(name)
	const hex = "0123456789ABCDEF"
	reserved := strings.ToUpper(strings.SplitN(name, ".", 2)[0])
	device := reserved == "CON" || reserved == "PRN" || reserved == "AUX" || reserved == "NUL" || reserved == "CONIN$" || reserved == "CONOUT$" || reserved == "CLOCK$" ||
		(len(reserved) == 4 && (strings.HasPrefix(reserved, "COM") || strings.HasPrefix(reserved, "LPT")) && reserved[3] >= '1' && reserved[3] <= '9')
	for i := 0; i < len(name); i++ {
		b := name[i]
		escape := b < 32 || b == 127 || strings.ContainsRune("~<>:\"/\\|?*", rune(b)) ||
			(!valid && b >= 128) || ((b == '.' || b == ' ') && i == len(name)-1) || (device && i == 0)
		if escape {
			out.WriteByte('~')
			out.WriteByte(hex[b>>4])
			out.WriteByte(hex[b&15])
		} else {
			out.WriteByte(b)
		}
	}
	return out.String()
}
func localName(name string) (string, error) {
	if !utf8.ValidString(name) || len(name) > 12288 {
		return "", linux.EINVAL
	}
	decoded := make([]byte, 0, len(name))
	unhex := func(b byte) int {
		if b >= '0' && b <= '9' {
			return int(b - '0')
		}
		if b >= 'A' && b <= 'F' {
			return int(b-'A') + 10
		}
		return -1
	}
	for i := 0; i < len(name); i++ {
		if name[i] != '~' {
			decoded = append(decoded, name[i])
			continue
		}
		if i+2 >= len(name) {
			return "", linux.EINVAL
		}
		a, b := unhex(name[i+1]), unhex(name[i+2])
		if a < 0 || b < 0 {
			return "", linux.EINVAL
		}
		decoded = append(decoded, byte(a*16+b))
		i += 2
	}
	value := string(decoded)
	if !nativeComponent(value) || wireName(value) != name {
		return "", linux.EINVAL
	}
	return value, nil
}

type node struct {
	session *atomicRenameSession
	control *atomicRenameControl
	templatefs.NoopFile
	owner      *export
	name       string           // Relative to owner.root, never a host path.
	children   map[string]*node // Synthetic attach/Windows drive roots only.
	qid        p9.QID
	mu         sync.Mutex
	file       *os.File
	writing    bool
	appendMode bool
	openAccess uint32
	pinned     *os.File
	pinAccess  uint32
	pinAppend  bool
	entries    p9.Dirents
	loaded     bool
}

var _ p9.File = (*node)(nil)

func (n *node) clone() *node {
	out := &node{owner: n.owner, name: n.name, children: n.children, qid: n.qid, session: n.session}
	if n.control != nil {
		out.control = &atomicRenameControl{session: n.control.session}
	}
	return out
}
func (n *node) info() (p9.QID, os.FileInfo, error) {
	if n.control != nil {
		return n.qid, nil, nil
	}
	if n.children != nil {
		return n.qid, nil, nil
	}
	var fi os.FileInfo
	var err error
	if n.file != nil {
		fi, err = n.file.Stat()
	} else if n.pinned != nil {
		fi, err = n.pinned.Stat()
	} else {
		fi, err = n.owner.root.Stat(n.name)
	}
	if err != nil {
		return p9.QID{}, nil, err
	}
	if !fi.IsDir() && !fi.Mode().IsRegular() {
		return p9.QID{}, nil, linux.EOPNOTSUPP
	}
	id, err := n.owner.id(n.name)
	if err != nil {
		return p9.QID{}, nil, err
	}
	return p9.QID{Type: p9.ModeFromOS(fi.Mode()).QIDType(), Path: id}, fi, nil
}
func (n *node) Walk(names []string) ([]p9.QID, p9.File, error) {
	if len(names) != 0 && n.pinned != nil {
		return nil, nil, linux.EOPNOTSUPP
	}
	current := n.clone()
	if len(names) == 0 && n.session != nil && n.session.pinnedClones {
		n.mu.Lock()
		pin := n.file
		access, appendMode := n.openAccess, n.appendMode
		if pin == nil {
			pin = n.pinned
			access = n.pinAccess
			appendMode = n.pinAppend
		}
		if pin != nil {
			var err error
			current.pinned, err = pinOpenFile(pin)
			if err != nil {
				n.mu.Unlock()
				return nil, nil, err
			}
			current.pinAccess, current.pinAppend = access, appendMode
		}
		n.mu.Unlock()
	}
	qids := make([]p9.QID, 0, len(names))
	for _, name := range names {
		if current.control != nil {
			return nil, nil, linux.ENOTDIR
		}
		_, fi, err := current.info()
		if err != nil {
			return nil, nil, err
		}
		if current.children == nil && !fi.IsDir() {
			return nil, nil, linux.ENOTDIR
		}
		if current.children != nil {
			child, ok := current.children[name]
			if !ok {
				return nil, nil, linux.ENOENT
			}
			current = child.clone()
		} else {
			part, err := localName(name)
			if err != nil {
				return nil, nil, err
			}
			current = &node{owner: current.owner, name: path.Join(current.name, part), session: current.session}
		}
		qid, _, err := current.info()
		if err != nil {
			return nil, nil, err
		}
		qids = append(qids, qid)
	}
	return qids, current, nil
}
func (n *node) GetAttr(req p9.AttrMask) (p9.QID, p9.AttrMask, p9.Attr, error) {
	n.mu.Lock()
	defer n.mu.Unlock()
	q, fi, err := n.info()
	if err != nil {
		return q, p9.AttrMask{}, p9.Attr{}, err
	}
	valid := p9.AttrMask{Mode: true, NLink: true, Size: true, UID: true, GID: true, MTime: true, CTime: true, ATime: true, Blocks: true, INo: true}
	if n.control != nil {
		return q, valid, p9.Attr{Mode: p9.ModeRegular | 0600, NLink: 1, Size: 16, BlockSize: 4096}, nil
	}
	if fi == nil {
		return q, valid, p9.Attr{Mode: p9.ModeDirectory | 0555, NLink: 1, BlockSize: 4096}, nil
	}
	attr := platformAttributes(fi)
	attr.Mode = p9.ModeFromOS(fi.Mode())
	attr.Size = uint64(fi.Size())
	attr.BlockSize = 4096
	if !n.owner.writable {
		attr.Mode = attr.Mode &^ 0222
	}
	return q, valid, attr, nil
}
func (n *node) Open(mode p9.OpenFlags) (p9.QID, uint32, error) {
	n.mu.Lock()
	defer n.mu.Unlock()
	if n.control != nil {
		return n.control.open(mode, n.qid)
	}
	if n.file != nil {
		return p9.QID{}, 0, linux.EBUSY
	}
	raw := uint32(mode)
	if raw == objectDeleteOpenFlags {
		if err := n.mutable(); err != nil {
			return p9.QID{}, 0, err
		}
		if n.session == nil || !n.session.pinnedClones || !supportsObjectDelete() {
			return p9.QID{}, 0, linux.EOPNOTSUPP
		}
		if n.pinned == nil {
			return p9.QID{}, 0, linux.EBADF
		}
		if n.name == "." {
			return p9.QID{}, 0, linux.EPERM
		}
		q, _, err := n.info()
		if err != nil {
			return p9.QID{}, 0, err
		}
		// This is deliberately not Tremove: p9's Tremove handler calls the
		// parent's pathname UnlinkAt and cannot express opened-object delete.
		if err = deleteOpenedObject(n.pinned, n); err != nil {
			return p9.QID{}, 0, err
		}
		n.pinned.Close()
		n.pinned = nil
		return q, 0, nil
	}
	access := raw & 3
	// Flags are Linux protocol values. Translate explicitly for each Go OS.
	if access == 3 || raw & ^uint32(3|0x200|0x400|0x10000|0x20000|0x80000|0x8000) != 0 {
		return p9.QID{}, 0, linux.EINVAL
	}
	write := access != 0 || raw&(0x200|0x400) != 0
	if write && (n.owner == nil || !n.owner.writable) {
		return p9.QID{}, 0, linux.EROFS
	}
	q, fi, err := n.info()
	if err != nil {
		return q, 0, err
	}
	if n.children != nil {
		if write {
			return q, 0, linux.EISDIR
		}
		return q, 0, nil
	}
	if fi.IsDir() && write {
		return q, 0, linux.EISDIR
	}
	flags := os.O_RDONLY
	if access == 1 {
		flags = os.O_WRONLY
	}
	if access == 2 {
		flags = os.O_RDWR
	}
	if raw&0x200 != 0 {
		flags |= os.O_TRUNC
	}
	if raw&0x400 != 0 {
		flags |= os.O_APPEND
	}
	var f *os.File
	if n.pinned != nil {
		rights := func(access uint32) uint32 {
			if access == 0 {
				return 1
			}
			if access == 1 {
				return 2
			}
			return 3
		}
		if rights(access)&^rights(n.pinAccess) != 0 || (raw&0x200 != 0 && rights(n.pinAccess)&2 == 0) || (n.pinAppend && (raw&0x400 == 0 || raw&0x200 != 0)) {
			return q, 0, linux.EACCES
		}
		f, err = reopenPinnedFile(n.pinned, flags)
	} else {
		f, err = n.owner.root.OpenFile(n.name, flags|extraOpenFlags(), 0)
	}
	if err != nil {
		return q, 0, err
	}
	actual, err := f.Stat()
	if err != nil {
		f.Close()
		return q, 0, err
	}
	if !actual.IsDir() && !actual.Mode().IsRegular() {
		f.Close()
		return q, 0, linux.EOPNOTSUPP
	}
	if n.pinned != nil {
		n.pinned.Close()
		n.pinned = nil
	}
	n.file = f
	n.openAccess = access
	n.writing = access != 0
	n.appendMode = raw&0x400 != 0
	return q, 0, nil
}
func (n *node) Close() error {
	n.mu.Lock()
	defer n.mu.Unlock()
	if n.control != nil {
		return n.control.close()
	}
	n.entries = nil
	if n.pinned != nil {
		n.pinned.Close()
		n.pinned = nil
	}
	if n.file != nil {
		err := n.file.Close()
		n.file = nil
		n.appendMode = false
		return err
	}
	return nil
}
func (n *node) ReadAt(p []byte, offset int64) (int, error) {
	n.mu.Lock()
	defer n.mu.Unlock()
	if n.control != nil {
		return n.control.read(p, offset)
	}
	if n.file == nil {
		return 0, linux.EBADF
	}
	if offset < 0 || len(p) > 1<<20 {
		return 0, linux.EINVAL
	}
	return n.file.ReadAt(p, offset)
}

// A 9P reply carries a count OR an error. Preserve any acknowledged prefix
// as a short Rwrite instead of losing it in the server's Rlerror conversion.
func acknowledgeWrite(n int, err error) (int, error) {
	if n > 0 {
		return n, nil
	}
	return n, err
}

func (n *node) WriteAt(p []byte, offset int64) (int, error) {
	n.mu.Lock()
	defer n.mu.Unlock()
	if n.control != nil {
		return n.control.writeFrame(p, offset)
	}
	if n.owner == nil || !n.owner.writable {
		return 0, linux.EROFS
	}
	if n.file == nil || !n.writing {
		return 0, linux.EBADF
	}
	if offset < 0 || len(p) > 1<<20 {
		return 0, linux.EINVAL
	}
	if n.appendMode {
		// The open descriptor carries O_APPEND. Let the kernel choose EOF for
		// this write atomically, ignoring the request's positional offset.
		// WriteAt rejects O_APPEND; Seek+Write would race other guest writers.
		return acknowledgeWrite(n.file.Write(p))
	}
	return acknowledgeWrite(n.file.WriteAt(p, offset))
}
func (n *node) FSync() error {
	n.mu.Lock()
	defer n.mu.Unlock()
	if n.file == nil {
		return nil
	}
	if !n.writing {
		return nil
	}
	return n.file.Sync()
}

// Open a separate cursor without retargeting the caller's open directory
// FID. Reopening the old name is insufficient: it may now name a different
// object after a rename, unlink, or replacement in the guest.
func (n *node) openDirectoryCursor(expected os.FileInfo) (*os.File, error) {
	cursor, err := n.owner.root.OpenFile(n.name, os.O_RDONLY|extraOpenFlags(), 0)
	if errors.Is(err, fs.ErrNotExist) {
		return nil, linux.EAGAIN
	}
	if err != nil {
		return nil, err
	}
	actual, err := cursor.Stat()
	if err != nil {
		cursor.Close()
		return nil, err
	}
	if !actual.IsDir() || !os.SameFile(expected, actual) {
		cursor.Close()
		return nil, linux.EAGAIN
	}
	return cursor, nil
}

// Build a whole page sequence privately. A failed restart must not make an
// old snapshot or partly scanned result available as a successful continuation.
func (n *node) directorySnapshot() (p9.Dirents, error) {
	var entries p9.Dirents
	if n.children != nil {
		for name, child := range n.children {
			q, _, err := child.info()
			if err != nil {
				continue
			}
			entries = append(entries, p9.Dirent{QID: q, Type: q.Type, Name: name})
		}
	} else {
		if n.file == nil {
			return nil, linux.EBADF
		}
		expected, err := n.file.Stat()
		if err != nil {
			return nil, err
		}
		if !expected.IsDir() {
			return nil, linux.ENOTDIR
		}
		cursor, err := n.openDirectoryCursor(expected)
		if err != nil {
			return nil, err
		}
		defer cursor.Close()
		for {
			batch, readErr := cursor.ReadDir(256)
			for _, entry := range batch {
				if len(entries) >= 262144 {
					return nil, linux.EOVERFLOW
				}
				child := &node{owner: n.owner, name: path.Join(n.name, entry.Name())}
				q, _, err := child.info()
				if err != nil {
					continue
				}
				entries = append(entries, p9.Dirent{QID: q, Type: q.Type, Name: wireName(entry.Name())})
			}
			if errors.Is(readErr, io.EOF) {
				break
			}
			if readErr != nil {
				return nil, readErr
			}
		}
		// The backing name used for entry metadata must still resolve to the
		// opened directory. This is not an atomic snapshot of guest changes.
		current, err := n.openDirectoryCursor(expected)
		if err != nil {
			return nil, err
		}
		current.Close()
	}
	sortEntries(entries)
	for i := range entries {
		entries[i].Offset = uint64(i + 1)
	}
	return entries, nil
}

func (n *node) Readdir(offset uint64, count uint32) (p9.Dirents, error) {
	if n.control != nil {
		return nil, linux.ENOTDIR
	}
	n.mu.Lock()
	defer n.mu.Unlock()
	if offset == 0 {
		n.entries, n.loaded = nil, false
		entries, err := n.directorySnapshot()
		if err != nil {
			return nil, err
		}
		n.entries, n.loaded = entries, true
	} else if !n.loaded {
		return nil, linux.EAGAIN
	}
	if count > 4096 {
		count = 4096
	}
	if offset >= uint64(len(n.entries)) {
		return nil, nil
	}
	end := offset + uint64(count)
	if end > uint64(len(n.entries)) {
		end = uint64(len(n.entries))
	}
	return append(p9.Dirents(nil), n.entries[offset:end]...), nil
}
func (n *node) mutable() error {
	if n.owner == nil || !n.owner.writable {
		return linux.EROFS
	}
	return nil
}
func (n *node) childName(name string) (string, error) {
	part, err := localName(name)
	if err != nil {
		return "", err
	}
	if n.children != nil {
		return "", linux.EROFS
	}
	return path.Join(n.name, part), nil
}
func (n *node) Create(name string, mode p9.OpenFlags, perm p9.FileMode, _ p9.UID, _ p9.GID) (p9.File, p9.QID, uint32, error) {
	if err := n.mutable(); err != nil {
		return nil, p9.QID{}, 0, err
	}
	child, err := n.childName(name)
	if err != nil {
		return nil, p9.QID{}, 0, err
	}
	access := uint32(mode) & 3
	if access == 3 || uint32(mode)&^uint32(3|0x40|0x80|0x200|0x400|0x80000|0x8000) != 0 {
		return nil, p9.QID{}, 0, linux.EINVAL
	}
	flags := os.O_CREATE | os.O_EXCL
	if access == 0 {
		flags |= os.O_RDONLY
	} else if access == 1 {
		flags |= os.O_WRONLY
	} else {
		flags |= os.O_RDWR
	}
	if uint32(mode)&0x400 != 0 {
		flags |= os.O_APPEND
	}
	f, err := n.owner.root.OpenFile(child, flags, fs.FileMode(perm)&0777)
	if err != nil {
		return nil, p9.QID{}, 0, err
	}
	out := &node{owner: n.owner, name: child, file: f, writing: access != 0, openAccess: access, appendMode: uint32(mode)&0x400 != 0, session: n.session}
	q, _, err := out.info()
	if err != nil {
		out.Close()
		return nil, p9.QID{}, 0, err
	}
	return out, q, 0, nil
}
func (n *node) Mkdir(name string, perm p9.FileMode, _ p9.UID, _ p9.GID) (p9.QID, error) {
	if err := n.mutable(); err != nil {
		return p9.QID{}, err
	}
	child, err := n.childName(name)
	if err != nil {
		return p9.QID{}, err
	}
	if err = n.owner.root.Mkdir(child, fs.FileMode(perm)&0777); err != nil {
		return p9.QID{}, err
	}
	out := &node{owner: n.owner, name: child, session: n.session}
	q, _, err := out.info()
	return q, err
}
func (n *node) UnlinkAt(name string, flags uint32) error {
	if err := n.mutable(); err != nil {
		return err
	}
	if flags != 0 && flags != 0x200 {
		return linux.EINVAL
	}
	child, err := n.childName(name)
	if err != nil {
		return err
	}
	fi, err := n.owner.root.Lstat(child)
	if err != nil {
		return err
	}
	if fi.IsDir() != (flags == 0x200) {
		if fi.IsDir() {
			return linux.EISDIR
		}
		return linux.ENOTDIR
	}
	return n.owner.root.Remove(child)
}
func (n *node) RenameAt(old string, target p9.File, new string) error {
	if n.session != nil {
		defer n.session.discard()
	}
	if targetNode, ok := target.(*node); ok && targetNode.session != nil && targetNode.session != n.session {
		defer targetNode.session.discard()
	}
	if err := n.mutable(); err != nil {
		return err
	}
	other, ok := target.(*node)
	if !ok || other.owner != n.owner {
		return linux.EXDEV
	}
	if n.session != other.session {
		return linux.EXDEV
	}
	a, err := n.childName(old)
	if err != nil {
		return err
	}
	b, err := other.childName(new)
	if err != nil {
		return err
	}
	// Consume even mismatched intents. Never silently downgrade an armed
	// operation to replacement semantics. Keep p9's normal rename handler.
	oldLeaf, newLeaf := path.Base(a), path.Base(b)
	if n.session != nil {
		atomic, err := n.session.consume(n, oldLeaf, other, newLeaf)
		if err != nil {
			return err
		}
		if atomic {
			return atomicRenamePaths(n.owner, n.name, oldLeaf, other.name, newLeaf)
		}
	} else if other.session != nil {
		if _, err := other.session.consume(n, oldLeaf, other, newLeaf); err != nil {
			return err
		}
	}
	return n.owner.root.Rename(a, b)
}
func (n *node) Renamed(parent p9.File, name string) {
	other, ok := parent.(*node)
	if !ok || other.owner != n.owner {
		return
	}
	value, err := other.childName(name)
	if err != nil {
		return
	}
	n.mu.Lock()
	n.name = value
	n.mu.Unlock()
}
func (n *node) SetAttr(mask p9.SetAttrMask, attr p9.SetAttr) error {
	if err := n.mutable(); err != nil {
		return err
	}
	if mask.UID || mask.GID {
		return linux.EOPNOTSUPP
	}
	if attr.Size > math.MaxInt64 || attr.ATimeSeconds > math.MaxInt64 || attr.MTimeSeconds > math.MaxInt64 || attr.ATimeNanoSeconds >= 1e9 || attr.MTimeNanoSeconds >= 1e9 {
		return linux.EINVAL
	}
	n.mu.Lock()
	defer n.mu.Unlock()
	// Pin one object for the whole request. In particular, never reopen the
	// old pathname when this FID already owns the replaced/unlinked object.
	if !mask.Size && !mask.Permissions && !mask.ATime && !mask.MTime {
		return nil
	}
	f := n.file
	writable := n.writing
	if f == nil && n.pinned != nil {
		f = n.pinned
		writable = n.pinAccess != 0 && !n.pinAppend
	}
	if f != nil && mask.Size && !writable {
		return linux.EBADF
	}
	if f == nil {
		var err error
		flags := os.O_RDONLY
		if mask.Size {
			flags = os.O_WRONLY
		}
		f, err = n.owner.root.OpenFile(n.name, flags|extraOpenFlags(), 0)
		if err != nil {
			return err
		}
		defer f.Close()
	}
	if mask.Size {
		if err := f.Truncate(int64(attr.Size)); err != nil {
			return err
		}
	}
	if mask.Permissions || mask.ATime || mask.MTime {
		metadata, closeMetadata, err := metadataHandle(f)
		if err != nil {
			return err
		}
		defer closeMetadata()
		f = metadata
	}
	if mask.Permissions {
		if err := f.Chmod(fs.FileMode(attr.Permissions) & 0777); err != nil {
			return err
		}
	}
	if mask.ATime || mask.MTime {
		fi, err := f.Stat()
		if err != nil {
			return err
		}
		at, mt := accessTime(fi), fi.ModTime()
		now := time.Now()
		if mask.ATime {
			at = now
			if mask.ATimeNotSystemTime {
				at = time.Unix(int64(attr.ATimeSeconds), int64(attr.ATimeNanoSeconds))
			}
		}
		if mask.MTime {
			mt = now
			if mask.MTimeNotSystemTime {
				mt = time.Unix(int64(attr.MTimeSeconds), int64(attr.MTimeNanoSeconds))
			}
		}
		return handleChtimes(f, at, mt)
	}
	return nil
}
func (n *node) StatFS() (p9.FSStat, error) {
	if n.owner == nil {
		return p9.FSStat{BlockSize: 4096, NameLength: 255}, nil
	}
	return filesystemStats(n.owner.root)
}

type attacher struct{ root *node }

func (a *attacher) Attach() (p9.File, error) { return atomicAttachment(a.root.children["root"]), nil }

func (n *node) Remove() error {
	if err := n.mutable(); err != nil {
		return err
	}
	n.mu.Lock()
	defer n.mu.Unlock()
	if n.name == "." {
		return linux.EPERM
	}
	opened := n.file
	if opened == nil {
		opened = n.pinned
	}
	if opened == nil {
		return linux.EOPNOTSUPP
	}
	// Direct backend callers also get object semantics. The upstream p9
	// Tremove handler does not call this method; named UnlinkAt stays distinct.
	return deleteOpenedObject(opened, n)
}
