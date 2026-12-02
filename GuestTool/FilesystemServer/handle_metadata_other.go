// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build !linux && !windows

package main

import (
	"github.com/hugelgupf/p9/linux"
	"os"
	"time"
)

func metadataHandle(file *os.File) (*os.File, func(), error)    { return file, func() {}, nil }
func handleChtimes(file *os.File, atime, mtime time.Time) error { return linux.EOPNOTSUPP }
