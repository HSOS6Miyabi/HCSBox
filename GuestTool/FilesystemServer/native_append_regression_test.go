// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"bytes"
	"errors"
	"os"
	"path/filepath"
	"runtime"
	"sync"
	"testing"

	"github.com/hugelgupf/p9/linux"
	"github.com/hugelgupf/p9/p9"
)

func TestNativeAppendCapabilityVersions(t *testing.T) {
	base := t.TempDir()
	e := tempExport(t, base, true)
	_, legacyExtension := startP9ClientAt(t, makeAttacher(map[string]*export{"": e}), atomicAttachName)
	legacyControl := openAtomicControl(t, legacyExtension)
	legacyCapability := make([]byte, 16)
	if n, err := legacyControl.ReadAt(legacyCapability, 0); err != nil || n != len(legacyCapability) ||
		!bytes.Equal(legacyCapability, []byte("NBRNAM01\x01\x00\x00\x00\x01\x00\x00\x00")) {
		t.Fatalf("legacy atomic capability=(%x,%d,%v); want fixed features=1 frame", legacyCapability, n, err)
	}

	_, extension := startP9ClientAt(t, makeAttacher(map[string]*export{"": e}), pinnedAttachName)
	ioControl := openAtomicControl(t, extension)
	ioCapability := make([]byte, 16)
	if n, err := ioControl.ReadAt(ioCapability, 0); err != nil || n != len(ioCapability) {
		t.Fatalf("read io capability=(%x,%d,%v)", ioCapability, n, err)
	}
	wantFeatures := uint32(3) // atomic rename + pinned clone
	if runtime.GOOS == "windows" {
		wantFeatures |= 4 // Windows handle-pinned delete, when supported by this platform build.
	}
	wantIOCapability := append([]byte("NBRNAM01\x01\x00\x00\x00"), byte(wantFeatures), 0, 0, 0)
	if !bytes.Equal(ioCapability, wantIOCapability) {
		t.Fatalf("io capability=%x; want known platform features=%x", ioCapability, wantIOCapability)
	}
}

func TestNativeAppendMixedConcurrentEOFWritesStayOnReplacedFID(t *testing.T) {
	base := t.TempDir()
	if err := os.WriteFile(filepath.Join(base, "source"), []byte("source"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(base, "target"), []byte("old-target"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	_, extension := startP9ClientAt(t, makeAttacher(map[string]*export{"": e}), pinnedAttachName)
	root := walkFile(t, extension, "root")
	control := openAtomicControl(t, extension)

	first := walkFile(t, root, "source")
	second := walkFile(t, root, "source")
	for _, f := range []p9.File{first, second} {
		if _, _, err := f.Open(p9.ReadWrite); err != nil {
			t.Fatalf("open mixed-access source: %v", err)
		}
	}
	appendHandles := []p9.File{walkFile(t, first), walkFile(t, second)}
	for _, f := range appendHandles {
		if _, _, err := f.Open(p9.WriteOnly | appendFlag); err != nil {
			t.Fatalf("open same-object append clone: %v", err)
		}
	}
	oldTarget := walkFile(t, root, "target")
	if _, _, err := oldTarget.Open(p9.ReadOnly); err != nil {
		t.Fatalf("open replaced target FID: %v", err)
	}
	if n, err := first.WriteAt([]byte("moved:"), 0); err != nil || n != len("moved:") {
		t.Fatalf("positioned write before rename=(%d,%v)", n, err)
	}

	// Move the open target away, then reuse its former path for the source.
	// The 9P atomic rename operation is deliberately no-replace.
	writeAtomicControl(t, control, draftAtomicFrame(1, "/", "target", "/", "displaced"))
	if err := root.RenameAt("target", root, "displaced"); err != nil {
		t.Fatalf("move open target FID before path reuse: %v", err)
	}
	writeAtomicControl(t, control, draftAtomicFrame(1, "/", "source", "/", "target"))
	if err := root.RenameAt("source", root, "target"); err != nil {
		t.Fatalf("rename source into reused target name: %v", err)
	}

	const writesPerHandle, blockSize = 60, 32
	payloads := [][]byte{bytes.Repeat([]byte{'A'}, blockSize), bytes.Repeat([]byte{'B'}, blockSize)}
	var wg sync.WaitGroup
	errs := make(chan error, len(appendHandles))
	for i, f := range appendHandles {
		payload := payloads[i]
		wg.Add(1)
		go func(f p9.File, payload []byte) {
			defer wg.Done()
			for offset := 0; offset < writesPerHandle; offset++ {
				n, err := f.WriteAt(payload, int64(offset)) // Native EOF writes deliberately use non-EOF offsets.
				if err != nil {
					errs <- err
					return
				}
				if n != len(payload) {
					errs <- errors.New("short append write")
					return
				}
			}
		}(f, payload)
	}
	wg.Wait()
	close(errs)
	for err := range errs {
		t.Errorf("concurrent append through pinned clone: %v", err)
	}

	for _, f := range appendHandles {
		_ = f.Close()
	}
	for _, f := range []p9.File{first, second} {
		_ = f.Close()
	}
	if got := readWireFile(t, root, "target"); len(got) != len("moved:")+writesPerHandle*2*blockSize || got[:len("moved:")] != "moved:" {
		t.Fatalf("new target does not contain moved source object: length=%d prefix=%q", len(got), got[:min(len(got), len("moved:"))])
	} else {
		data := []byte(got[len("moved:"):])
		for i := 0; i < len(data); i += blockSize {
			chunk := data[i : i+blockSize]
			if !bytes.Equal(chunk, payloads[0]) && !bytes.Equal(chunk, payloads[1]) {
				t.Fatalf("concurrent append block %d was interleaved or corrupted", i/blockSize)
			}
		}
	}
	if got := readWireFile(t, root, "displaced"); got != "old-target" {
		t.Fatalf("old target object at displaced path=%q", got)
	}
	oldContents := make([]byte, len("old-target")+1)
	if n, err := oldTarget.ReadAt(oldContents, 0); err != nil {
		t.Fatalf("read displaced target handle: %v", err)
	} else if n != len("old-target") || string(oldContents[:n]) != "old-target" {
		t.Fatalf("stale target FID changed: %q (n=%d)", oldContents[:n], n)
	}
}

func TestNativeAppendPinnedCloneCannotElevateAccessOrDropAppendOnly(t *testing.T) {
	base := t.TempDir()
	seed := filepath.Join(base, "seed")
	if err := os.WriteFile(seed, []byte("original"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	_, extension := startP9ClientAt(t, makeAttacher(map[string]*export{"": e}), pinnedAttachName)
	root := walkFile(t, extension, "root")

	readOnly := walkFile(t, root, "seed")
	if _, _, err := readOnly.Open(p9.ReadOnly); err != nil {
		t.Fatal(err)
	}
	readPin := walkFile(t, readOnly)
	if _, _, err := readPin.Open(p9.WriteOnly); !errors.Is(err, linux.EACCES) {
		t.Fatalf("readonly pin write escalation=%v; want EACCES", err)
	}
	_ = readPin.Close()
	_ = readOnly.Close()

	writeOnly := walkFile(t, root, "seed")
	if _, _, err := writeOnly.Open(p9.WriteOnly); err != nil {
		t.Fatal(err)
	}
	writePin := walkFile(t, writeOnly)
	if _, _, err := writePin.Open(p9.ReadOnly); !errors.Is(err, linux.EACCES) {
		t.Fatalf("writeonly pin read escalation=%v; want EACCES", err)
	}
	_ = writePin.Close()
	_ = writeOnly.Close()

	appendOnly := walkFile(t, root, "seed")
	if _, _, err := appendOnly.Open(p9.WriteOnly | appendFlag); err != nil {
		t.Fatal(err)
	}
	appendPin := walkFile(t, appendOnly)
	if _, _, err := appendPin.Open(p9.WriteOnly); !errors.Is(err, linux.EACCES) {
		t.Fatalf("append-only pin allowed removal of append constraint: %v", err)
	}
	_ = appendPin.Close()
	_ = appendOnly.Close()
}
