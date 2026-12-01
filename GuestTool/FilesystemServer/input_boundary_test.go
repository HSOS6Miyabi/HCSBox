package main

import (
	"errors"
	"os"
	"strings"
	"testing"

	"github.com/hugelgupf/p9/linux"
	"github.com/hugelgupf/p9/p9"
)

// These requests exercise the production 9P decoder/server path over net.Pipe.
// The only filesystem is an empty t.TempDir export; no guest or mounted path is used.
func TestClientRequestsRejectMalformedAndOverlongNames(t *testing.T) {
	dir := t.TempDir()
	export := tempExport(t, dir, true)
	_, root := startExportClient(t, export)

	cases := []struct {
		name string
		wire string
	}{
		{name: "raw NUL", wire: "a\x00b"},
		{name: "raw invalid UTF-8", wire: string([]byte{'x', 0xff, 'y'})},
		{name: "overlong component", wire: strings.Repeat("a", 4097)},
		{name: "overlong encoded-name limit", wire: strings.Repeat("x", 12289)},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if _, _, err := root.Walk([]string{tc.wire}); !errors.Is(err, linux.EINVAL) {
				t.Errorf("client Walk(%q) error=%v; want EINVAL", tc.name, err)
			}
			if _, _, _, err := root.Create(tc.wire, p9.ReadWrite, 0600, 0, 0); !errors.Is(err, linux.EINVAL) {
				t.Errorf("client Create(%q) error=%v; want EINVAL", tc.name, err)
			}
		})
	}
	entries, err := os.ReadDir(dir)
	if err != nil {
		t.Fatal(err)
	}
	if len(entries) != 0 {
		t.Fatalf("malformed requests created filesystem entries: %v", entries)
	}
}
