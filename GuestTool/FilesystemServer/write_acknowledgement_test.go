// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
package main

import (
	"errors"
	"testing"

	"github.com/hugelgupf/p9/linux"
)

func TestWriteAcknowledgement(t *testing.T) {
	tests := []struct {
		name    string
		count   int
		err     error
		wantErr error
	}{
		{"acknowledged short prefix", 3, linux.ENOSPC, nil},
		{"no bytes acknowledged", 0, linux.ENOSPC, linux.ENOSPC},
		{"normal successful write", 7, nil, nil},
		{"empty successful write", 0, nil, nil},
	}
	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			count, err := acknowledgeWrite(tc.count, tc.err)
			if count != tc.count || !errors.Is(err, tc.wantErr) {
				t.Fatalf("acknowledgeWrite(%d, %v) = (%d, %v), want (%d, %v)", tc.count, tc.err, count, err, tc.count, tc.wantErr)
			}
		})
	}
}
