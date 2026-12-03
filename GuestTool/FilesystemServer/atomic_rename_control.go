// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"encoding/binary"
	"io"
	"path"
	"strings"
	"sync"

	"github.com/hugelgupf/p9/linux"
	"github.com/hugelgupf/p9/p9"
)

// This attachment only prepares the semantics of the next standard 9P rename.
// The rename still passes through p9's handler and its pathTree/Renamed updates.
// It never accepts commands, arbitrary native paths, file descriptors or code.
const atomicAttachName = "nanabox-atomic-v1"
const pinnedAttachName = "nanabox-io-v1"
const atomicMagic = "NBRNAM01"
const atomicMaximumFrame = 65536

// A fixed typed operation, only on an unopened same-object pinned clone in an
// io-capable attachment. Low access bits stay ReadOnly for p9 directory checks.
const objectDeleteOpenFlags uint32 = 0x80000000

type atomicRenameIntent struct {
	owner                                  *export
	oldParent, oldLeaf, newParent, newLeaf string
}
type atomicRenameSession struct {
	mu           sync.Mutex
	root         *node
	pending      *atomicRenameIntent
	poisoned     bool
	pinnedClones bool
}
type atomicRenameControl struct {
	session *atomicRenameSession
	opened  bool
	write   bool
}

func sessionNode(n *node, session *atomicRenameSession) *node {
	out := n.clone()
	out.session = session
	if n.children != nil {
		out.children = make(map[string]*node, len(n.children))
		for name, child := range n.children {
			out.children[name] = sessionNode(child, session)
		}
	}
	return out
}
func atomicAttachment(root *node) *node {
	attachment := func(pinned bool) *node {
		s := &atomicRenameSession{pinnedClones: pinned}
		s.root = sessionNode(root, s)
		control := &node{session: s, control: &atomicRenameControl{session: s}, qid: p9.QID{Path: nextIdentity.Add(1)}}
		extension := synthetic(map[string]*node{"root": s.root, "control": control})
		extension.session = s
		return extension
	}
	// Keep the old capability bytes exactly stable for already shipped hosts.
	return synthetic(map[string]*node{"root": root.clone(), atomicAttachName: attachment(false), pinnedAttachName: attachment(true)})
}

func (c *atomicRenameControl) open(mode p9.OpenFlags, q p9.QID) (p9.QID, uint32, error) {
	if c.opened {
		return p9.QID{}, 0, linux.EBUSY
	}
	if uint32(mode) != 0 && uint32(mode) != 2 {
		return p9.QID{}, 0, linux.EINVAL
	}
	c.opened, c.write = true, uint32(mode) == 2
	return q, atomicMaximumFrame, nil
}
func (c *atomicRenameControl) close() error {
	if c.opened {
		c.session.mu.Lock()
		if c.session.pending != nil {
			c.session.pending = nil
			c.session.poisoned = true
		}
		c.session.mu.Unlock()
		c.opened = false
	}
	return nil
}
func (c *atomicRenameControl) read(p []byte, offset int64) (int, error) {
	if !c.opened {
		return 0, linux.EBADF
	}
	if offset < 0 {
		return 0, linux.EINVAL
	}
	capability := []byte(atomicMagic + "\x01\x00\x00\x00\x01\x00\x00\x00")
	if c.session.pinnedClones {
		capability[12] |= 2
		if supportsObjectDelete() {
			capability[12] |= 4
		}
	}
	if offset >= int64(len(capability)) {
		return 0, io.EOF
	}
	n := copy(p, capability[offset:])
	if n < len(p) {
		return n, io.EOF
	}
	return n, nil
}

func atomicStrings(data []byte) ([]string, error) {
	values := make([]string, 0, 4)
	for i := 0; i < 4; i++ {
		if len(data) < 2 {
			return nil, linux.EINVAL
		}
		n := int(binary.LittleEndian.Uint16(data))
		data = data[2:]
		if n > len(data) {
			return nil, linux.EINVAL
		}
		values = append(values, string(data[:n]))
		data = data[n:]
	}
	if len(data) != 0 {
		return nil, linux.EINVAL
	}
	return values, nil
}

// Resolve only through the root exposed by this attachment; decode exactly the
// same components as ordinary Walk. Never accept a host-native absolute path.
func (s *atomicRenameSession) parent(wire string) (*node, error) {
	if wire == "" || wire[0] != '/' || len(wire) > 32768 {
		return nil, linux.EINVAL
	}
	parts := []string{}
	if wire != "/" {
		parts = strings.Split(wire[1:], "/")
		if len(parts) > 1024 {
			return nil, linux.EINVAL
		}
		for _, part := range parts {
			if len(part) > 1020 {
				return nil, linux.EINVAL
			}
			if _, err := localName(part); err != nil {
				return nil, err
			}
		}
	}
	_, file, err := s.root.Walk(parts)
	if err != nil {
		return nil, err
	}
	n, ok := file.(*node)
	if !ok {
		file.Close()
		return nil, linux.EINVAL
	}
	defer n.Close()
	if n.owner == nil || n.children != nil || n.session != s {
		return nil, linux.EXDEV
	}
	_, fi, err := n.info()
	if err != nil {
		return nil, err
	}
	if !fi.IsDir() {
		return nil, linux.ENOTDIR
	}
	return n, nil
}
func (c *atomicRenameControl) writeFrame(data []byte, offset int64) (int, error) {
	if !c.opened || !c.write {
		return 0, linux.EBADF
	}
	s := c.session
	s.mu.Lock()
	defer s.mu.Unlock()
	fail := func(err error) (int, error) { s.pending = nil; s.poisoned = true; return 0, err }
	if offset != 0 || len(data) < 12 || len(data) > atomicMaximumFrame || string(data[:8]) != atomicMagic {
		return fail(linux.EINVAL)
	}
	op := binary.LittleEndian.Uint32(data[8:12])
	if op == 2 {
		if len(data) != 12 {
			return fail(linux.EINVAL)
		}
		s.pending = nil
		s.poisoned = false
		return len(data), nil
	}
	if op != 1 {
		return fail(linux.EOPNOTSUPP)
	}
	if s.poisoned || s.pending != nil {
		return fail(linux.EBUSY)
	}
	values, err := atomicStrings(data[12:])
	if err != nil {
		return fail(err)
	}
	a, err := s.parent(values[0])
	if err != nil {
		return fail(err)
	}
	b, err := s.parent(values[2])
	if err != nil {
		return fail(err)
	}
	if a.owner != b.owner {
		return fail(linux.EXDEV)
	}
	if !a.owner.writable {
		return fail(linux.EROFS)
	}
	oldLeaf, err := localName(values[1])
	if err != nil || len(values[1]) > 1020 {
		return fail(linux.EINVAL)
	}
	newLeaf, err := localName(values[3])
	if err != nil || len(values[3]) > 1020 {
		return fail(linux.EINVAL)
	}
	s.pending = &atomicRenameIntent{a.owner, a.name, oldLeaf, b.name, newLeaf}
	return len(data), nil
}

func (s *atomicRenameSession) consume(old *node, oldLeaf string, target *node, newLeaf string) (bool, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.poisoned {
		return false, linux.EINVAL
	}
	intent := s.pending
	s.pending = nil
	if intent == nil {
		return false, nil
	}
	if old.session != s || target.session != s || intent.owner != old.owner || intent.owner != target.owner ||
		intent.oldParent != old.name || intent.newParent != target.name || intent.oldLeaf != oldLeaf || intent.newLeaf != newLeaf {
		return false, linux.EINVAL
	}
	return true, nil
}

func (s *atomicRenameSession) discard() {
	s.mu.Lock()
	s.pending = nil
	s.mu.Unlock()
}

func atomicRenamePaths(owner *export, oldParent, oldLeaf, newParent, newLeaf string) error {
	// Keep leaf names separate from root-bound parents on every platform.
	if !nativeComponent(oldLeaf) || !nativeComponent(newLeaf) || path.IsAbs(oldParent) || path.IsAbs(newParent) {
		return linux.EINVAL
	}
	return platformRenameNoReplace(owner.root, oldParent, oldLeaf, newParent, newLeaf)
}
