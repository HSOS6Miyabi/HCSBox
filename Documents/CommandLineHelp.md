# Command-line help

From a normal Windows shell, run:

```powershell
& .\NanaBox.exe --help
```

The aliases `-h`, `/?` and `?` print the same text. It exits immediately,
does not initialize the graphical application, start a VM, access the host
runtime, or request administrator permission. Output is written to inherited
standard output (including a redirect or pipeline). A GUI-subsystem process
without an inherited standard output attempts to attach to the existing
parent console; it never opens a new console. If no output is available it
returns a nonzero Windows error code. Extra arguments to a help option return
`ERROR_INVALID_PARAMETER` (87).

The help lists ordinary startup and local read-only typed configuration
validation. Normal startup may still request administrator permission.
[Read-only configuration checks](ConfigurationCheck.md) describe the
separate validation command.
