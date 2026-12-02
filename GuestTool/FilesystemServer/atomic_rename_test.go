// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"encoding/binary"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/hugelgupf/p9/linux"
	"github.com/hugelgupf/p9/p9"
)

func draftAtomicFrame(op uint32, values ...string) []byte {
	frame := append([]byte(nil), []byte(atomicMagic)...)
	var word [4]byte
	binary.LittleEndian.PutUint32(word[:], op)
	frame = append(frame, word[:]...)
	for _, value := range values {
		var size [2]byte
		binary.LittleEndian.PutUint16(size[:], uint16(len(value)))
		frame = append(frame, size[:]...)
		frame = append(frame, []byte(value)...)
	}
	return frame
}

func directAtomicControl(t *testing.T, root *node) *atomicRenameControl {
	t.Helper()
	attachment := atomicAttachment(root)
	extension := attachment.children[atomicAttachName]
	controlNode := extension.children["control"]
	control := controlNode.control
	if control == nil {
		t.Fatal("atomic attachment did not expose a control node")
	}
	if _, _, err := control.open(p9.ReadWrite, controlNode.qid); err != nil {
		t.Fatalf("open control: %v", err)
	}
	t.Cleanup(func() { _ = control.close() })
	return control
}

func startAtomicExportClient(t *testing.T, e *export) (*p9.Client, p9.File) {
	t.Helper()
	return startP9ClientAt(t, makeAttacher(map[string]*export{"": e}), atomicAttachName)
}

func openAtomicControl(t *testing.T, extension p9.File) p9.File {
	t.Helper()
	control := walkFile(t, extension, "control")
	if _, _, err := control.Open(p9.ReadWrite); err != nil {
		t.Fatalf("open atomic control: %v", err)
	}
	t.Cleanup(func() { _ = control.Close() })
	return control
}

func writeAtomicControl(t *testing.T, control p9.File, frame []byte) {
	t.Helper()
	n, err := control.WriteAt(frame, 0)
	if err != nil {
		t.Fatalf("write atomic control frame (%d bytes): %v", len(frame), err)
	}
	if n != len(frame) {
		t.Fatalf("control wrote %d bytes; want %d", n, len(frame))
	}
}

func TestAtomicRenameControlFrameBoundsAndClear(t *testing.T) {
	e := tempExport(t, t.TempDir(), true)
	control := directAtomicControl(t, &node{owner: e, name: "."})

	parts := make([]string, 128)
	for i := range parts {
		size := 247
		if i < 3 {
			size = 248
		}
		parts[i] = strings.Repeat("a", size)
	}
	parent := "/" + strings.Join(parts, "/")
	if len(parent) != 31747 {
		t.Fatalf("test parent length=%d; want 31747", len(parent))
	}
	atLimit := draftAtomicFrame(1, parent, strings.Repeat("o", 1011), parent, strings.Repeat("n", 1011))
	if len(atLimit) != atomicMaximumFrame {
		t.Fatalf("test frame length=%d; want %d", len(atLimit), atomicMaximumFrame)
	}
	if _, err := control.writeFrame(atLimit, 0); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("maximum-size frame was not parsed and resolved: got %v; want a missing-parent error", err)
	}
	if !control.session.poisoned || control.session.pending != nil {
		t.Fatal("failed ARM did not poison and clear pending state")
	}
	if _, err := control.writeFrame(draftAtomicFrame(1, "/", "x", "/", "y"), 0); !errors.Is(err, linux.EBUSY) {
		t.Fatalf("ARM while poisoned returned %v; want EBUSY", err)
	}
	if n, err := control.writeFrame(draftAtomicFrame(2), 0); err != nil || n != 12 {
		t.Fatalf("CLEAR after max-size failure=(%d,%v); want (12,nil)", n, err)
	}
	if control.session.poisoned || control.session.pending != nil {
		t.Fatal("successful CLEAR did not reset the session")
	}

	tests := []struct {
		name   string
		frame  []byte
		offset int64
		want   error
	}{
		{name: "one byte over maximum", frame: append(append([]byte(nil), atLimit...), 0), want: linux.EINVAL},
		{name: "nonzero offset", frame: draftAtomicFrame(2), offset: 1, want: linux.EINVAL},
		{name: "trailing CLEAR byte", frame: append(draftAtomicFrame(2), 0), want: linux.EINVAL},
		{name: "short header", frame: []byte(atomicMagic), want: linux.EINVAL},
		{name: "unknown operation", frame: draftAtomicFrame(99), want: linux.EOPNOTSUPP},
		{name: "truncated string", frame: append(draftAtomicFrame(1), 1, 0), want: linux.EINVAL},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			if _, err := control.writeFrame(test.frame, test.offset); !errors.Is(err, test.want) {
				t.Fatalf("writeFrame returned %v; want %v", err, test.want)
			}
			if !control.session.poisoned || control.session.pending != nil {
				t.Fatal("bad frame left reusable pending state")
			}
			if n, err := control.writeFrame(draftAtomicFrame(2), 0); err != nil || n != 12 {
				t.Fatalf("CLEAR after malformed frame=(%d,%v); want (12,nil)", n, err)
			}
		})
	}
}

func TestAtomicRenameDuplicateArmAndOneShotClear(t *testing.T) {
	e := tempExport(t, t.TempDir(), true)
	control := directAtomicControl(t, &node{owner: e, name: "."})
	arm := draftAtomicFrame(1, "/", "old", "/", "new")
	if n, err := control.writeFrame(arm, 0); err != nil || n != len(arm) {
		t.Fatalf("first ARM=(%d,%v); want (%d,nil)", n, err, len(arm))
	}
	if control.session.pending == nil || control.session.poisoned {
		t.Fatal("successful ARM did not create a live intent")
	}
	if _, err := control.writeFrame(arm, 0); !errors.Is(err, linux.EBUSY) {
		t.Fatalf("duplicate ARM returned %v; want EBUSY", err)
	}
	if control.session.pending != nil || !control.session.poisoned {
		t.Fatal("duplicate ARM did not discard the intent and poison the session")
	}
	if n, err := control.writeFrame(draftAtomicFrame(2), 0); err != nil || n != 12 {
		t.Fatalf("CLEAR after duplicate ARM=(%d,%v); want (12,nil)", n, err)
	}
	if control.session.pending != nil || control.session.poisoned {
		t.Fatal("CLEAR did not reset duplicate-ARM poison")
	}
	if n, err := control.writeFrame(arm, 0); err != nil || n != len(arm) {
		t.Fatalf("ARM after CLEAR=(%d,%v); want (%d,nil)", n, err, len(arm))
	}
}

func TestAtomicRenameReadOnlyAndExportMismatch(t *testing.T) {
	readOnly := tempExport(t, t.TempDir(), false)
	control := directAtomicControl(t, &node{owner: readOnly, name: "."})
	if _, err := control.writeFrame(draftAtomicFrame(1, "/", "old", "/", "new"), 0); !errors.Is(err, linux.EROFS) {
		t.Fatalf("read-only ARM returned %v; want EROFS", err)
	}
	if control.session.pending != nil || !control.session.poisoned {
		t.Fatal("read-only ARM did not clear and poison pending state")
	}
	if _, err := control.writeFrame(draftAtomicFrame(2), 0); err != nil {
		t.Fatalf("CLEAR after read-only ARM: %v", err)
	}

	left := tempExport(t, t.TempDir(), true)
	right := tempExport(t, t.TempDir(), true)
	root := synthetic(map[string]*node{
		"left":  {owner: left, name: "."},
		"right": {owner: right, name: "."},
	})
	control = directAtomicControl(t, root)
	if _, err := control.writeFrame(draftAtomicFrame(1, "/left", "old", "/right", "new"), 0); !errors.Is(err, linux.EXDEV) {
		t.Fatalf("cross-export ARM returned %v; want EXDEV", err)
	}
	if control.session.pending != nil || !control.session.poisoned {
		t.Fatal("cross-export ARM did not clear and poison pending state")
	}
}

func TestAtomicRenameReadOnlyAndExportMismatchAtP9Boundary(t *testing.T) {
	readOnly := tempExport(t, t.TempDir(), false)
	_, extension := startAtomicExportClient(t, readOnly)
	control := openAtomicControl(t, extension)
	capability := make([]byte, 16)
	if n, err := control.ReadAt(capability, 0); err != nil || n != len(capability) {
		t.Fatalf("read-only control capability=(%d,%v)", n, err)
	}
	if string(capability) != atomicMagic+"\x01\x00\x00\x00\x01\x00\x00\x00" {
		t.Fatalf("read-only control returned invalid capability %q", capability)
	}
	if n, err := control.WriteAt(draftAtomicFrame(1, "/", "old", "/", "new"), 0); !errors.Is(err, linux.EROFS) || n != 0 {
		t.Fatalf("read-only ARM=(%d,%v); want (0,EROFS)", n, err)
	}
	writeAtomicControl(t, control, draftAtomicFrame(2))

	left := tempExport(t, t.TempDir(), true)
	right := tempExport(t, t.TempDir(), true)
	attacher := makeAttacher(map[string]*export{"left": left, "right": right})
	_, extension = startP9ClientAt(t, attacher, atomicAttachName)
	control = openAtomicControl(t, extension)
	if n, err := control.WriteAt(draftAtomicFrame(1, "/left", "old", "/right", "new"), 0); !errors.Is(err, linux.EXDEV) || n != 0 {
		t.Fatalf("cross-export ARM=(%d,%v); want (0,EXDEV)", n, err)
	}
	writeAtomicControl(t, control, draftAtomicFrame(2))
}

func TestAtomicRenameAttachCapabilityAndLegacyRoot(t *testing.T) {
	dir := t.TempDir()
	if err := os.WriteFile(filepath.Join(dir, "marker"), []byte("sentinel"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, dir, true)
	client, extension := startAtomicExportClient(t, e)

	control := openAtomicControl(t, extension)
	capability := make([]byte, 16)
	n, err := control.ReadAt(capability, 0)
	if err != nil || n != 16 || string(capability) != atomicMagic+"\x01\x00\x00\x00\x01\x00\x00\x00" {
		t.Fatalf("capability=(%d,%q,%v)", n, capability, err)
	}
	dataRoot := walkFile(t, extension, "root")
	if got := readWireFile(t, dataRoot, "marker"); got != "sentinel" {
		t.Fatalf("extension root returned marker %q", got)
	}

	legacy, err := client.Attach("root")
	if err != nil {
		t.Fatalf("legacy root attach: %v", err)
	}
	t.Cleanup(func() { _ = legacy.Close() })
	if got := readWireFile(t, legacy, "marker"); got != "sentinel" {
		t.Fatalf("legacy root returned marker %q", got)
	}
	if _, _, err := legacy.Walk([]string{atomicAttachName}); err == nil {
		t.Fatal("legacy root unexpectedly exposed the atomic extension")
	}
}

func TestAtomicRenameCrossAttachmentRejectedByP9Handler(t *testing.T) {
	base := t.TempDir()
	for _, dir := range []string{"src", "dst"} {
		if err := os.Mkdir(filepath.Join(base, dir), 0700); err != nil {
			t.Fatal(err)
		}
	}
	if err := os.WriteFile(filepath.Join(base, "src", "item"), []byte("source"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	client, first := startAtomicExportClient(t, e)
	second, err := client.Attach(atomicAttachName)
	if err != nil {
		t.Fatalf("second atomic attachment: %v", err)
	}
	t.Cleanup(func() { _ = second.Close() })

	control := openAtomicControl(t, first)
	writeAtomicControl(t, control, draftAtomicFrame(1, "/src", "item", "/dst", "item"))
	oldParent := walkFile(t, first, "root", "src")
	newParent := walkFile(t, second, "root", "dst")
	if err := oldParent.RenameAt("item", newParent, "item"); !errors.Is(err, linux.EXDEV) {
		t.Fatalf("cross-attachment Trenameat returned %v; want EXDEV", err)
	}
	if got, err := os.ReadFile(filepath.Join(base, "src", "item")); err != nil || string(got) != "source" {
		t.Fatalf("cross-attachment rename changed source: %q, %v", got, err)
	}
	if _, err := os.Stat(filepath.Join(base, "dst", "item")); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("cross-attachment rename created destination: %v", err)
	}
	// The rejected Trenameat must discard the first attachment's one-shot
	// intent. A new ARM can be accepted before the client clears the session.
	next := draftAtomicFrame(1, "/src", "item", "/dst", "item")
	if n, err := control.WriteAt(next, 0); err != nil || n != len(next) {
		t.Fatalf("ARM after cross-attachment rejection=(%d,%v)", n, err)
	}
	writeAtomicControl(t, control, draftAtomicFrame(2))
}

func TestAtomicRenameEEXISTPreservesConcurrentGuestCreate(t *testing.T) {
	base := t.TempDir()
	for _, dir := range []string{"src", "dst"} {
		if err := os.Mkdir(filepath.Join(base, dir), 0700); err != nil {
			t.Fatal(err)
		}
	}
	sourcePath := filepath.Join(base, "src", "item")
	targetPath := filepath.Join(base, "dst", "item")
	if err := os.WriteFile(sourcePath, []byte("source"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	_, extension := startAtomicExportClient(t, e)
	control := openAtomicControl(t, extension)
	writeAtomicControl(t, control, draftAtomicFrame(1, "/src", "item", "/dst", "item"))

	armed := make(chan struct{})
	created := make(chan error, 1)
	go func() {
		<-armed
		created <- os.WriteFile(targetPath, []byte("guest-created"), 0600)
	}()
	close(armed)
	if err := <-created; err != nil {
		t.Fatalf("concurrent guest create: %v", err)
	}
	source := walkFile(t, extension, "root", "src")
	target := walkFile(t, extension, "root", "dst")
	err := source.RenameAt("item", target, "item")
	if errors.Is(err, linux.EOPNOTSUPP) {
		if got, readErr := os.ReadFile(targetPath); readErr != nil || string(got) != "guest-created" {
			t.Fatalf("unsupported backend modified target: %q, %v", got, readErr)
		}
		if got, readErr := os.ReadFile(sourcePath); readErr != nil || string(got) != "source" {
			t.Fatalf("unsupported backend modified source: %q, %v", got, readErr)
		}
		t.Skipf("backend failed closed because the host does not support renameat2(RENAME_NOREPLACE)")
	}
	if !errors.Is(err, linux.EEXIST) {
		t.Fatalf("no-replace Trenameat returned %v; want EEXIST", err)
	}
	if got, err := os.ReadFile(targetPath); err != nil || string(got) != "guest-created" {
		t.Fatalf("atomic rename overwrote the guest-created destination: %q, %v", got, err)
	}
	if got, err := os.ReadFile(sourcePath); err != nil || string(got) != "source" {
		t.Fatalf("EEXIST rename changed the source: %q, %v", got, err)
	}
}

func TestAtomicRenameP9HandlerKeepsFIDAndPathTreeConsistent(t *testing.T) {
	base := t.TempDir()
	for _, dir := range []string{"src", "dst"} {
		if err := os.Mkdir(filepath.Join(base, dir), 0700); err != nil {
			t.Fatal(err)
		}
	}
	content := []byte("open-fid-survives-rename")
	if err := os.WriteFile(filepath.Join(base, "src", "item"), content, 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	_, extension := startAtomicExportClient(t, e)
	control := openAtomicControl(t, extension)
	dataRoot := walkFile(t, extension, "root")
	oldParent := walkFile(t, dataRoot, "src")
	newParent := walkFile(t, dataRoot, "dst")
	openFile := walkFile(t, oldParent, "item")
	if _, _, err := openFile.Open(p9.ReadOnly); err != nil {
		t.Fatalf("open source FID: %v", err)
	}
	t.Cleanup(func() { _ = openFile.Close() })

	writeAtomicControl(t, control, draftAtomicFrame(1, "/src", "item", "/dst", "renamed"))
	if err := oldParent.RenameAt("item", newParent, "renamed"); err != nil {
		if errors.Is(err, linux.EOPNOTSUPP) {
			if got, readErr := os.ReadFile(filepath.Join(base, "src", "item")); readErr != nil || string(got) != string(content) {
				t.Fatalf("unsupported backend modified source: %q, %v", got, readErr)
			}
			if _, statErr := os.Stat(filepath.Join(base, "dst", "renamed")); !errors.Is(statErr, os.ErrNotExist) {
				t.Fatalf("unsupported backend created destination: %v", statErr)
			}
			t.Skipf("host kernel or filesystem does not support atomic no-replace rename")
		}
		t.Fatalf("atomic Trenameat: %v", err)
	}
	if _, _, attr, err := openFile.GetAttr(p9.AttrMask{Mode: true, Size: true}); err != nil || attr.Size != uint64(len(content)) {
		t.Fatalf("open FID after rename: size=%d err=%v", attr.Size, err)
	}
	newFile := walkFile(t, newParent, "renamed")
	if _, _, attr, err := newFile.GetAttr(p9.AttrMask{Mode: true, Size: true}); err != nil || attr.Size != uint64(len(content)) {
		t.Fatalf("new path after rename: size=%d err=%v", attr.Size, err)
	}
	oldQID, _, _, err := openFile.GetAttr(p9.AttrMask{Mode: true})
	if err != nil {
		t.Fatalf("old open FID QID after rename: %v", err)
	}
	newQID, _, _, err := newFile.GetAttr(p9.AttrMask{Mode: true})
	if err != nil {
		t.Fatalf("new path QID after rename: %v", err)
	}
	if oldQID.Path != newQID.Path {
		t.Fatalf("old FID qid path=%d, new path qid=%d", oldQID.Path, newQID.Path)
	}
	if got := readWireFile(t, dataRoot, "dst", "renamed"); got != string(content) {
		t.Fatalf("renamed file contents=%q", got)
	}
	if _, _, err := oldParent.Walk([]string{"item"}); err == nil {
		t.Fatal("old path still resolves after Trenameat")
	}
}

func TestAtomicRenameDirectoryAndDescendantFIDs(t *testing.T) {
	base := t.TempDir()
	sourceTree := filepath.Join(base, "src", "tree", "sub")
	targetRoot := filepath.Join(base, "dst")
	if err := os.MkdirAll(sourceTree, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(targetRoot, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(filepath.Join(targetRoot, "existing"), 0700); err != nil {
		t.Fatal(err)
	}
	content := []byte("directory-descendant-fid")
	if err := os.WriteFile(filepath.Join(sourceTree, "leaf"), content, 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(targetRoot, "existing", "keep"), []byte("keep"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	_, extension := startAtomicExportClient(t, e)
	control := openAtomicControl(t, extension)
	dataRoot := walkFile(t, extension, "root")
	source := walkFile(t, dataRoot, "src")
	target := walkFile(t, dataRoot, "dst")
	tree := walkFile(t, source, "tree")
	descendant := walkFile(t, tree, "sub", "leaf")

	writeAtomicControl(t, control, draftAtomicFrame(1, "/src", "tree", "/dst", "existing"))
	err := source.RenameAt("tree", target, "existing")
	if errors.Is(err, linux.EOPNOTSUPP) {
		if got, readErr := os.ReadFile(filepath.Join(sourceTree, "leaf")); readErr != nil || string(got) != string(content) {
			t.Fatalf("unsupported backend modified source tree: %q, %v", got, readErr)
		}
		if got, readErr := os.ReadFile(filepath.Join(targetRoot, "existing", "keep")); readErr != nil || string(got) != "keep" {
			t.Fatalf("unsupported backend modified destination tree: %q, %v", got, readErr)
		}
		t.Skipf("host kernel or filesystem does not support atomic no-replace rename")
	}
	if err == nil {
		t.Fatal("directory rename unexpectedly replaced an existing destination")
	}
	if !errors.Is(err, linux.EEXIST) {
		t.Fatalf("directory rename over an existing destination returned %v; want EEXIST", err)
	}
	if got, err := os.ReadFile(filepath.Join(sourceTree, "leaf")); err != nil || string(got) != string(content) {
		t.Fatalf("rejected directory rename changed source tree: %q, %v", got, err)
	}
	if got, err := os.ReadFile(filepath.Join(targetRoot, "existing", "keep")); err != nil || string(got) != "keep" {
		t.Fatalf("rejected directory rename changed destination tree: %q, %v", got, err)
	}
	writeAtomicControl(t, control, draftAtomicFrame(2))

	writeAtomicControl(t, control, draftAtomicFrame(1, "/src", "tree", "/dst", "moved"))
	if err := source.RenameAt("tree", target, "moved"); err != nil {
		t.Fatalf("atomic directory rename: %v", err)
	}
	if _, _, attr, err := descendant.GetAttr(p9.AttrMask{Mode: true, Size: true}); err != nil || attr.Size != uint64(len(content)) {
		t.Fatalf("descendant FID after directory rename: size=%d err=%v", attr.Size, err)
	}
	moved := walkFile(t, target, "moved", "sub", "leaf")
	oldQID, _, _, err := descendant.GetAttr(p9.AttrMask{Mode: true})
	if err != nil {
		t.Fatalf("descendant FID qid after directory rename: %v", err)
	}
	newQID, _, _, err := moved.GetAttr(p9.AttrMask{Mode: true})
	if err != nil {
		t.Fatalf("new descendant path qid: %v", err)
	}
	if oldQID.Path != newQID.Path {
		t.Fatalf("descendant FID qid=%d, new path qid=%d", oldQID.Path, newQID.Path)
	}
	if got := readWireFile(t, dataRoot, "dst", "moved", "sub", "leaf"); got != string(content) {
		t.Fatalf("directory descendant contents=%q", got)
	}
	if _, err := os.Stat(filepath.Join(base, "src", "tree")); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("old directory path still exists: %v", err)
	}
}

func TestAtomicRenameDirectoryWithoutOpenDescendants(t *testing.T) {
	base := t.TempDir()
	sourceTree := filepath.Join(base, "src", "tree")
	targetRoot := filepath.Join(base, "dst")
	if err := os.MkdirAll(sourceTree, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(targetRoot, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(sourceTree, "leaf"), []byte("directory"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	_, extension := startAtomicExportClient(t, e)
	control := openAtomicControl(t, extension)
	dataRoot := walkFile(t, extension, "root")
	source := walkFile(t, dataRoot, "src")
	target := walkFile(t, dataRoot, "dst")

	writeAtomicControl(t, control, draftAtomicFrame(1, "/src", "tree", "/dst", "moved"))
	if err := source.RenameAt("tree", target, "moved"); err != nil {
		if errors.Is(err, linux.EOPNOTSUPP) {
			t.Skipf("host kernel or filesystem does not support atomic no-replace rename")
		}
		t.Fatalf("directory rename with no open descendants: %v", err)
	}
	if got, err := os.ReadFile(filepath.Join(targetRoot, "moved", "leaf")); err != nil || string(got) != "directory" {
		t.Fatalf("renamed directory contents=%q err=%v", got, err)
	}
	if _, err := os.Stat(filepath.Join(base, "src", "tree")); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("old directory path remains after rename: %v", err)
	}
}

func TestAtomicRenameIntentConsumedOnErrorAndUnarmedReplay(t *testing.T) {
	base := t.TempDir()
	for _, dir := range []string{"src", "dst"} {
		if err := os.Mkdir(filepath.Join(base, dir), 0700); err != nil {
			t.Fatal(err)
		}
	}
	targetPath := filepath.Join(base, "dst", "item")
	if err := os.WriteFile(targetPath, []byte("old-target"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	_, extension := startAtomicExportClient(t, e)
	control := openAtomicControl(t, extension)
	source := walkFile(t, extension, "root", "src")
	target := walkFile(t, extension, "root", "dst")

	writeAtomicControl(t, control, draftAtomicFrame(1, "/src", "item", "/dst", "item"))
	err := source.RenameAt("item", target, "item")
	if errors.Is(err, linux.EOPNOTSUPP) {
		if got, readErr := os.ReadFile(targetPath); readErr != nil || string(got) != "old-target" {
			t.Fatalf("unsupported backend modified destination: %q, %v", got, readErr)
		}
		t.Skipf("host kernel or filesystem does not support atomic no-replace rename")
	}
	if !errors.Is(err, linux.ENOENT) {
		t.Fatalf("armed rename of missing source returned %v; want ENOENT", err)
	}
	writeAtomicControl(t, control, draftAtomicFrame(2))

	if err := os.WriteFile(filepath.Join(base, "src", "item"), []byte("new-source"), 0600); err != nil {
		t.Fatal(err)
	}
	// Replaying only the ordinary Trenameat must not reuse the consumed ARM.
	// The legacy, unarmed path keeps 9P replacement semantics.
	if err := source.RenameAt("item", target, "item"); err != nil {
		t.Fatalf("unarmed rename after failed ARM: %v", err)
	}
	if got, err := os.ReadFile(targetPath); err != nil || string(got) != "new-source" {
		t.Fatalf("unarmed replay did not use ordinary rename semantics: %q, %v", got, err)
	}
	if _, err := os.Stat(filepath.Join(base, "src", "item")); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("unarmed replay left source in place: %v", err)
	}
}

func TestAtomicRenameMismatchIsRejectedAndConsumesIntent(t *testing.T) {
	base := t.TempDir()
	for _, dir := range []string{"src", "dst"} {
		if err := os.Mkdir(filepath.Join(base, dir), 0700); err != nil {
			t.Fatal(err)
		}
	}
	sourcePath := filepath.Join(base, "src", "item")
	targetPath := filepath.Join(base, "dst", "item")
	wrongPath := filepath.Join(base, "dst", "wrong")
	if err := os.WriteFile(sourcePath, []byte("source"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(targetPath, []byte("old-target"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	_, extension := startAtomicExportClient(t, e)
	control := openAtomicControl(t, extension)
	source := walkFile(t, extension, "root", "src")
	target := walkFile(t, extension, "root", "dst")

	writeAtomicControl(t, control, draftAtomicFrame(1, "/src", "item", "/dst", "item"))
	if err := source.RenameAt("item", target, "wrong"); !errors.Is(err, linux.EINVAL) {
		t.Fatalf("mismatched Trenameat returned %v; want EINVAL", err)
	}
	if got, err := os.ReadFile(sourcePath); err != nil || string(got) != "source" {
		t.Fatalf("mismatched Trenameat changed source: %q, %v", got, err)
	}
	if got, err := os.ReadFile(targetPath); err != nil || string(got) != "old-target" {
		t.Fatalf("mismatched Trenameat changed destination: %q, %v", got, err)
	}
	if _, err := os.Stat(wrongPath); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("mismatched Trenameat created wrong destination: %v", err)
	}
	writeAtomicControl(t, control, draftAtomicFrame(2))

	// The rejected mismatch consumes the ARM. A subsequent ordinary rename
	// keeps replacement semantics instead of reusing no-replace state.
	if err := source.RenameAt("item", target, "item"); err != nil {
		t.Fatalf("unarmed rename after mismatch: %v", err)
	}
	if got, err := os.ReadFile(targetPath); err != nil || string(got) != "source" {
		t.Fatalf("ordinary rename after mismatch returned %q, %v", got, err)
	}
}
