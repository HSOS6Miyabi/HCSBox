// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"bytes"
	"errors"
	"os"
	"path/filepath"
	"sync"
	"testing"

	"github.com/hugelgupf/p9/linux"
	"github.com/hugelgupf/p9/p9"
)

const appendFlag = p9.OpenFlags(0x400)

func TestP9OpenAppendIgnoresWriteOffset(t *testing.T) {
	base := t.TempDir()
	seed := filepath.Join(base, "seed")
	if err := os.WriteFile(seed, []byte("abc"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	_, root := startExportClient(t, e)
	f := walkFile(t, root, "seed")
	if _, _, err := f.Open(p9.WriteOnly | appendFlag); err != nil {
		t.Fatalf("Open append: %v", err)
	}
	if n, err := f.WriteAt([]byte("d"), 0); err != nil || n != 1 {
		t.Fatalf("append at offset 0=(%d,%v)", n, err)
	}
	if n, err := f.WriteAt([]byte("e"), 4096); err != nil || n != 1 {
		t.Fatalf("append at non-EOF offset=(%d,%v)", n, err)
	}
	if err := f.Close(); err != nil {
		t.Fatal(err)
	}
	if got, err := os.ReadFile(seed); err != nil || string(got) != "abcde" {
		t.Fatalf("append content=%q, err=%v", got, err)
	}
}

func TestP9CreateAppendIgnoresWriteOffset(t *testing.T) {
	base := t.TempDir()
	e := tempExport(t, base, true)
	_, root := startExportClient(t, e)
	f, _, _, err := root.Create("new", p9.WriteOnly|appendFlag, 0600, 0, 0)
	if err != nil {
		t.Fatalf("Create append: %v", err)
	}
	if n, err := f.WriteAt([]byte("x"), 99); err != nil || n != 1 {
		t.Fatalf("first append=(%d,%v)", n, err)
	}
	if n, err := f.WriteAt([]byte("y"), 0); err != nil || n != 1 {
		t.Fatalf("second append=(%d,%v)", n, err)
	}
	if err := f.Close(); err != nil {
		t.Fatal(err)
	}
	if got, err := os.ReadFile(filepath.Join(base, "new")); err != nil || string(got) != "xy" {
		t.Fatalf("created append content=%q, err=%v", got, err)
	}
}

func TestP9ReadOnlyExportRejectsAppendOpenAndCreate(t *testing.T) {
	base := t.TempDir()
	seed := filepath.Join(base, "seed")
	if err := os.WriteFile(seed, []byte("abc"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, false)
	_, root := startExportClient(t, e)
	f := walkFile(t, root, "seed")
	if _, _, err := f.Open(p9.WriteOnly | appendFlag); !errors.Is(err, linux.EROFS) {
		t.Fatalf("read-only append Open error=%v; want EROFS", err)
	}
	if _, _, _, err := root.Create("new", p9.WriteOnly|appendFlag, 0600, 0, 0); !errors.Is(err, linux.EROFS) {
		t.Fatalf("read-only append Create error=%v; want EROFS", err)
	}
	if got, err := os.ReadFile(seed); err != nil || string(got) != "abc" {
		t.Fatalf("read-only seed changed to %q, err=%v", got, err)
	}
	if _, err := os.Stat(filepath.Join(base, "new")); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("read-only Create left a path: %v", err)
	}
}

func TestP9AppendWritesFromTwoHandlesAreAtomic(t *testing.T) {
	base := t.TempDir()
	seed := filepath.Join(base, "seed")
	if err := os.WriteFile(seed, nil, 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, base, true)
	_, root := startExportClient(t, e)
	first := walkFile(t, root, "seed")
	second := walkFile(t, root, "seed")
	for _, f := range []p9.File{first, second} {
		if _, _, err := f.Open(p9.WriteOnly | appendFlag); err != nil {
			t.Fatalf("Open append handle: %v", err)
		}
	}
	const writes = 40
	const block = 64
	payloadA := bytes.Repeat([]byte{'A'}, block)
	payloadB := bytes.Repeat([]byte{'B'}, block)
	var wg sync.WaitGroup
	errs := make(chan error, writes*2)
	writeMany := func(f p9.File, payload []byte) {
		defer wg.Done()
		for i := 0; i < writes; i++ {
			n, err := f.WriteAt(payload, 0)
			if err != nil {
				errs <- err
				return
			}
			if n != len(payload) {
				errs <- errors.New("short append write")
				return
			}
		}
	}
	wg.Add(2)
	go writeMany(first, payloadA)
	go writeMany(second, payloadB)
	wg.Wait()
	close(errs)
	for err := range errs {
		t.Errorf("concurrent append: %v", err)
	}
	_ = first.Close()
	_ = second.Close()

	got, err := os.ReadFile(seed)
	if err != nil {
		t.Fatal(err)
	}
	if len(got) != writes*2*block {
		t.Fatalf("append size=%d; want %d", len(got), writes*2*block)
	}
	for i := 0; i < len(got); i += block {
		chunk := got[i : i+block]
		if !bytes.Equal(chunk, payloadA) && !bytes.Equal(chunk, payloadB) {
			t.Fatalf("append block %d interleaved or corrupted: %q", i/block, chunk)
		}
	}
}
