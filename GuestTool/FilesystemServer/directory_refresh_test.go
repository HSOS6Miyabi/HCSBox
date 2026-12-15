// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"syscall"
	"testing"

	"github.com/hugelgupf/p9/linux"
	"github.com/hugelgupf/p9/p9"
)

func writeDirectoryFixture(t *testing.T, dir, name string) {
	t.Helper()
	if err := os.WriteFile(filepath.Join(dir, name), nil, 0600); err != nil {
		t.Fatal(err)
	}
}

func requireDirectoryPage(t *testing.T, dir p9.File, offset uint64, count uint32, want string) p9.Dirents {
	t.Helper()
	entries, err := dir.Readdir(offset, count)
	if err != nil {
		t.Fatalf("Readdir(%d, %d) failed: %v", offset, count, err)
	}
	names := make([]string, 0, len(entries))
	for i, entry := range entries {
		names = append(names, entry.Name)
		if entry.Offset != offset+uint64(i)+1 {
			t.Fatalf("Readdir(%d, %d) returned unexpected cookie %d for %q", offset, count, entry.Offset, entry.Name)
		}
	}
	if got := fmt.Sprint(names); got != want {
		t.Fatalf("Readdir(%d, %d) = %s; want %s", offset, count, got, want)
	}
	return entries
}

func TestDirectoryRestartRefreshesSameWireFID(t *testing.T) {
	base := t.TempDir()
	watched := filepath.Join(base, "watched")
	if err := os.Mkdir(watched, 0700); err != nil {
		t.Fatal(err)
	}
	writeDirectoryFixture(t, watched, "a")
	writeDirectoryFixture(t, watched, "c")
	e := tempExport(t, base, false)
	_, root := startExportClient(t, e)
	dir := walkFile(t, root, "watched")
	t.Cleanup(func() { _ = dir.Close() })
	if _, _, err := dir.Open(p9.ReadOnly); err != nil {
		t.Fatal(err)
	}

	// 32 wire bytes admits one of these two entries; save its actual cookie.
	first := requireDirectoryPage(t, dir, 0, 32, "[a]")
	afterA := first[0].Offset
	if err := os.Remove(filepath.Join(watched, "c")); err != nil {
		t.Fatal(err)
	}
	writeDirectoryFixture(t, watched, "b")
	requireDirectoryPage(t, dir, afterA, 256, "[c]")
	requireDirectoryPage(t, dir, 0, 256, "[a b]")
	requireDirectoryPage(t, dir, afterA, 256, "[b]")
	requireDirectoryPage(t, dir, 0, 256, "[a b]")
}

func TestDirectoryRestartDoesNotRetargetWireFID(t *testing.T) {
	base := t.TempDir()
	watched := filepath.Join(base, "watched")
	if err := os.Mkdir(watched, 0700); err != nil {
		t.Fatal(err)
	}
	writeDirectoryFixture(t, watched, "old")
	e := tempExport(t, base, false)
	_, root := startExportClient(t, e)
	dir := walkFile(t, root, "watched")
	t.Cleanup(func() { _ = dir.Close() })
	if _, _, err := dir.Open(p9.ReadOnly); err != nil {
		t.Fatal(err)
	}
	requireRetry := func(offset uint64) {
		t.Helper()
		entries, err := dir.Readdir(offset, 256)
		if len(entries) != 0 || !errors.Is(err, linux.EAGAIN) {
			t.Fatalf("Readdir(%d) returned %v, %v; want no entries and EAGAIN", offset, entries, err)
		}
	}
	requireDirectoryPage(t, dir, 0, 256, "[old]")
	rename := func(from, to string) {
		t.Helper()
		if err := e.root.Rename(from, to); err != nil {
			// Some Windows filesystems do not allow renaming open directories.
			const windowsSharingViolation = syscall.Errno(32)
			if runtime.GOOS == "windows" && errors.Is(err, windowsSharingViolation) {
				t.Skipf("filesystem prevents renaming the open directory: %v", err)
			}
			t.Fatal(err)
		}
	}
	rename("watched", "moved")
	requireRetry(0)
	requireRetry(1)

	if err := os.Mkdir(watched, 0700); err != nil {
		t.Fatal(err)
	}
	writeDirectoryFixture(t, watched, "replacement")
	requireRetry(0)
	requireRetry(1)

	rename("watched", "replacement")
	rename("moved", "watched")
	writeDirectoryFixture(t, watched, "other")
	requireDirectoryPage(t, dir, 0, 256, "[old other]")
}

func TestDirectoryRestartFollowsProtocolRename(t *testing.T) {
	base := t.TempDir()
	original := filepath.Join(base, "original")
	if err := os.Mkdir(original, 0700); err != nil {
		t.Fatal(err)
	}
	writeDirectoryFixture(t, original, "old")
	e := tempExport(t, base, true)
	_, root := startExportClient(t, e)
	dir := walkFile(t, root, "original")
	t.Cleanup(func() { _ = dir.Close() })
	if _, _, err := dir.Open(p9.ReadOnly); err != nil {
		t.Fatal(err)
	}
	requireDirectoryPage(t, dir, 0, 256, "[old]")
	if err := root.RenameAt("original", root, "new"); err != nil {
		t.Fatal(err)
	}
	writeDirectoryFixture(t, filepath.Join(base, "new"), "added")
	requireDirectoryPage(t, dir, 0, 256, "[added old]")
}
