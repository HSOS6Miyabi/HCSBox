// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build windows

package main

import (
	"errors"
	"os"
	"testing"

	"github.com/hugelgupf/p9/linux"
)

func openPinnedTestDirectory(t *testing.T, root *os.Root, name string) (*os.File, *os.File) {
	t.Helper()
	opened, err := root.OpenFile(name, os.O_RDONLY, 0)
	if err != nil {
		t.Fatal(err)
	}
	pinned, err := pinOpenFile(opened)
	if err != nil {
		opened.Close()
		t.Fatalf("pin opened directory: %T: %v", err, err)
	}
	return opened, pinned
}

func TestDeleteOpenedEmptyDirectoryDiagnostic(t *testing.T) {
	root, err := os.OpenRoot(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	if err := root.Mkdir("empty", 0755); err != nil {
		t.Fatal(err)
	}
	opened, pinned := openPinnedTestDirectory(t, root, "empty")
	location := &node{owner: &export{root: root, writable: true}, name: "empty"}

	if err := deleteOpenedObject(pinned, location); err != nil {
		var pathErr *os.PathError
		if errors.As(err, &pathErr) {
			t.Fatalf("delete opened empty directory: PathError.Op=%q Err=%T(%v)", pathErr.Op, pathErr.Err, pathErr.Err)
		}
		t.Fatalf("delete opened empty directory: %T: %v", err, err)
	}
	if err := pinned.Close(); err != nil {
		t.Fatal(err)
	}
	if err := opened.Close(); err != nil {
		t.Fatal(err)
	}
	if _, err := root.Stat("empty"); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("deleteOpenedObject succeeded but directory remains (stat error %v)", err)
	}
}

func TestDeleteOpenedDirectoryLocationMismatchRefused(t *testing.T) {
	root, err := os.OpenRoot(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	for _, name := range []string{"empty-a", "empty-b"} {
		if err := root.Mkdir(name, 0755); err != nil {
			t.Fatal(err)
		}
	}
	opened, pinned := openPinnedTestDirectory(t, root, "empty-a")
	defer opened.Close()
	defer pinned.Close()
	location := &node{owner: &export{root: root, writable: true}, name: "empty-b"}

	err = deleteOpenedObject(pinned, location)
	if err == nil {
		t.Fatal("deleteOpenedObject accepted a location naming a different directory")
	}
	if !errors.Is(err, linux.EACCES) {
		t.Fatalf("mismatched directory identity error=%T(%v), want EACCES", err, err)
	}
	for _, name := range []string{"empty-a", "empty-b"} {
		if _, err := root.Stat(name); err != nil {
			t.Fatalf("directory %q changed after identity mismatch: %v", name, err)
		}
	}
}
