// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"os"
	"path/filepath"
	"testing"

	"github.com/hugelgupf/p9/p9"
)

func TestPhase2OpenFIDMetadataAfterReplaceStaysOnOldObject(t *testing.T) {
	base := t.TempDir()
	source := filepath.Join(base, "source")
	target := filepath.Join(base, "target")
	const replacement = "new occupant with different size"
	if err := os.WriteFile(source, []byte(replacement), 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(target, []byte("old object"), 0640); err != nil {
		t.Fatal(err)
	}

	e := tempExport(t, base, true)
	old, err := e.root.OpenFile("target", os.O_RDWR, 0)
	if err != nil {
		t.Fatal(err)
	}
	n := &node{owner: e, name: "target", file: old, writing: true}
	t.Cleanup(func() { _ = n.Close() })
	if err := e.root.Rename("source", "target"); err != nil {
		t.Fatal(err)
	}

	before, err := e.root.Stat("target")
	if err != nil {
		t.Fatal(err)
	}
	if err := n.SetAttr(p9.SetAttrMask{Permissions: true}, p9.SetAttr{Permissions: 0400}); err != nil {
		t.Fatalf("set permissions through old FID: %v", err)
	}
	mask := p9.SetAttrMask{ATime: true, MTime: true, ATimeNotSystemTime: true, MTimeNotSystemTime: true}
	attr := p9.SetAttr{ATimeSeconds: 1600000000, MTimeSeconds: 1600000001}
	if err := n.SetAttr(mask, attr); err != nil {
		t.Fatalf("set times through old FID: %v", err)
	}
	after, err := e.root.Stat("target")
	if err != nil {
		t.Fatal(err)
	}
	if before.Mode().Perm() != after.Mode().Perm() || !before.ModTime().Equal(after.ModTime()) || before.Size() != after.Size() {
		t.Fatalf("replacement metadata changed: before=%v size=%d mtime=%v after=%v size=%d mtime=%v",
			before.Mode().Perm(), before.Size(), before.ModTime(), after.Mode().Perm(), after.Size(), after.ModTime())
	}
	got, err := os.ReadFile(target)
	if err != nil || string(got) != replacement {
		t.Fatalf("replacement content changed: %q, %v", got, err)
	}
	oldInfo, err := old.Stat()
	if err != nil || oldInfo.Size() != int64(len("old object")) {
		t.Fatalf("open FID no longer identifies displaced object: %+v, %v", oldInfo, err)
	}
}
