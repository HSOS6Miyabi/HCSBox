// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build windows

package main

import (
	"os"
	"os/exec"
	"path/filepath"
	"testing"

	"github.com/hugelgupf/p9/p9"
	"golang.org/x/sys/windows"
)

func testVolumeSupportsReparsePoints(t *testing.T, dir string) bool {
	t.Helper()
	f, err := os.Open(dir)
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()

	var volumeName, fileSystemName [260]uint16
	var serial, maximumComponentLength, flags uint32
	if err := windows.GetVolumeInformationByHandle(windows.Handle(f.Fd()),
		&volumeName[0], uint32(len(volumeName)), &serial, &maximumComponentLength,
		&flags, &fileSystemName[0], uint32(len(fileSystemName))); err != nil {
		t.Fatalf("query temporary test volume capabilities: %v", err)
	}
	return flags&windows.FILE_SUPPORTS_REPARSE_POINTS != 0
}

func createTestDirectoryJunction(t *testing.T, base, linkName, targetName string) string {
	t.Helper()
	if !testVolumeSupportsReparsePoints(t, base) {
		t.Skip("temporary test volume does not support reparse points")
	}

	// Relative names keep the cmd.exe command independent of spaces in TEMP.
	command := exec.Command("cmd.exe", "/d", "/c", "mklink /J "+linkName+" "+targetName)
	command.Dir = base
	output, err := command.CombinedOutput()
	if err != nil {
		t.Fatalf("mklink /J failed on a volume that advertises reparse support: %v (%s)", err, output)
	}

	link := filepath.Join(base, linkName)
	attributes, err := windows.GetFileAttributes(windows.StringToUTF16Ptr(link))
	if err != nil {
		t.Fatalf("inspect created directory junction: %v", err)
	}
	if attributes&windows.FILE_ATTRIBUTE_REPARSE_POINT == 0 {
		t.Fatal("mklink /J did not create a reparse point")
	}
	return link
}

func TestP9WalkRejectsExternalDirectoryJunction(t *testing.T) {
	base := t.TempDir()
	rootPath := filepath.Join(base, "root")
	outside := filepath.Join(base, "outside")
	if err := os.Mkdir(rootPath, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(outside, 0700); err != nil {
		t.Fatal(err)
	}
	secretPath := filepath.Join(outside, "sentinel.txt")
	if err := os.WriteFile(secretPath, []byte("outside sentinel"), 0600); err != nil {
		t.Fatal(err)
	}
	createTestDirectoryJunction(t, base, filepath.Join("root", "escape"), "outside")

	e := tempExport(t, rootPath, false)
	_, root := startExportClient(t, e)
	if _, _, err := root.Walk([]string{"escape", "sentinel.txt"}); err == nil {
		t.Fatal("9P Walk followed an external junction outside the export root")
	}
	if got, err := os.ReadFile(secretPath); err != nil || string(got) != "outside sentinel" {
		t.Fatalf("outside sentinel changed: %q, %v", got, err)
	}
}

func TestP9GuestRenameKeepsOpenedFIDMetadataAndWritesOnRenamedObject(t *testing.T) {
	base := t.TempDir()
	rootPath := filepath.Join(base, "root")
	outside := filepath.Join(base, "outside")
	if err := os.Mkdir(rootPath, 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(outside, 0700); err != nil {
		t.Fatal(err)
	}
	outsidePath := filepath.Join(outside, "sentinel.txt")
	if err := os.WriteFile(outsidePath, []byte("outside sentinel"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(rootPath, "seed.txt"), []byte("original data"), 0600); err != nil {
		t.Fatal(err)
	}
	e := tempExport(t, rootPath, true)
	_, root := startExportClient(t, e)
	opened := walkFile(t, root, "seed.txt")
	if _, _, err := opened.Open(p9.ReadWrite); err != nil {
		t.Fatalf("open original FID: %v", err)
	}
	t.Cleanup(func() { _ = opened.Close() })

	if err := root.RenameAt("seed.txt", root, "moved.txt"); err != nil {
		t.Fatalf("guest rename: %v", err)
	}
	parent := walkFile(t, root)
	replacement, _, _, err := parent.Create("seed.txt", p9.ReadWrite, 0600, 0, 0)
	if err != nil {
		t.Fatalf("guest create replacement: %v", err)
	}
	if n, err := replacement.WriteAt([]byte("replacement"), 0); err != nil || n != len("replacement") {
		t.Fatalf("write replacement=(%d,%v)", n, err)
	}
	if err := replacement.Close(); err != nil {
		t.Fatalf("close replacement: %v", err)
	}

	if err := opened.SetAttr(p9.SetAttrMask{Size: true}, p9.SetAttr{Size: 2}); err != nil {
		t.Fatalf("truncate through old FID: %v", err)
	}
	if n, err := opened.WriteAt([]byte("XY"), 0); err != nil || n != 2 {
		t.Fatalf("write through old FID=(%d,%v)", n, err)
	}
	const mtime = int64(1600000000)
	if err := opened.SetAttr(p9.SetAttrMask{MTime: true, MTimeNotSystemTime: true},
		p9.SetAttr{MTimeSeconds: uint64(mtime)}); err != nil {
		t.Fatalf("set time through old FID: %v", err)
	}
	_, _, attr, err := opened.GetAttr(p9.AttrMask{Size: true, MTime: true})
	if err != nil || attr.Size != 2 || attr.MTimeSeconds != uint64(mtime) {
		t.Fatalf("old FID attrs=(size %d, mtime %d, err %v)", attr.Size, attr.MTimeSeconds, err)
	}
	if got := readWireFile(t, root, "moved.txt"); got != "XY" {
		t.Fatalf("renamed file=%q", got)
	}
	if got := readWireFile(t, root, "seed.txt"); got != "replacement" {
		t.Fatalf("replacement was modified: %q", got)
	}

	if err := root.RenameAt("moved.txt", root, "../outside/escaped.txt"); err == nil {
		t.Fatal("guest 9P RenameAt accepted a parent-traversal destination")
	}
	if got, err := os.ReadFile(outsidePath); err != nil || string(got) != "outside sentinel" {
		t.Fatalf("outside sentinel changed after rejected guest rename: %q, %v", got, err)
	}
}
