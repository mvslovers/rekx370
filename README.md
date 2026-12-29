# REXX/370

**REXX Interpreter for MVS 3.8j — Interface-compatible with IBM TSO/E Version 2 REXX**

## Overview

REXX/370 is a from-scratch implementation of a REXX language interpreter for MVS 3.8j,
designed to be interface-compatible with the TSO/E Version 2 REXX specification
(SC28-1883-0, December 1988).

### Design Goals

- **IBM Interface Compatibility** — Identical control block layouts (ENVBLOCK, PARMBLOCK,
  EXECBLK, INSTBLK, EVALBLOCK, SHVBLOCK), compatible IRXxxxx programming services,
  compatible replaceable routine interfaces
- **Reentrant** — All modules RENT, all working storage via GETMAIN, no static data
  modification. Multiple concurrent REXX environments in the same address space.
- **Embeddable** — Usable from HTTPD (CGI), ISPF, UFSD, Batch, STCs via
  replaceable I/O routines (SAY/PULL hooks)
- **SAA Procedures Language Compliance** — Full REXX language as defined by SAA CPI

### Non-Goals (for now)

- DBCS support (Appendix B — deferred)
- ISPEXEC / ISREDIT integration (requires ISPF)
- 31-bit addressing (MVS 3.8j is 24-bit only)

## Project Structure

```
asm/          Assembler source
docs/         Documentation for users
include/      C headers, including the IBM-compatible control blocks (irx.h)
internals/    Documentation for maintainers
mbt/          Build tool (Git submodule)
scripts/      Helper scripts
src/          C source
test/         Tests for the host and for MVS
tso/          TSO integration: patched IBM TSO modules and their test driver
build/        Build output (created by make)
```

## Build

The project is cross-built on Linux or macOS. It needs:

- CC/370 (cc370) and LIBC/370 (libc370), with `cc370`, `as370`, `ld370` and `ar370` on the
  `PATH`. The [CC/370 installation instructions](https://github.com/mvslovers/cc370#install-a-release)
  install both, together with the assembler macros (maclib370). LIBC/370 must be at least the
  version named under `[toolchain]` in `project.toml`; the build stops on an older one.
- GNU Make, Git and Python 3.12 or later
- a C compiler for the host, callable as `cc` (for the host tests)
- network access to GitHub

The build tool, [mbt](https://github.com/mvslovers/mbt), comes as a Git submodule.
`make test-host` compiles lstring370 from source and expects it next to this repository,
in `../lstring370`, at the version that `mbt.lock` names.

Starting in an empty directory:

```sh
git clone https://github.com/mvslovers/rekx370.git
git clone https://github.com/mvslovers/lstring370.git
cd rekx370
git submodule update --init
lstring=$(python3 -c 'import json; print(json.load(open("mbt.lock"))["mvslovers/lstring370"]["version"])')
git -C ../lstring370 checkout -q "v$lstring"
make deps       # download the released lstring370 library into .mbt/deps
make            # build the load modules into build/
make test-host  # build and run the tests on the host
```

Run `make deps` before the first `make`; without it the build stops with an error that does
not name the missing dependency.

## Architecture

See: [REXX/370 Architecture Design](internals/architecture.md) and the
[Notion Concept Page](https://www.notion.so/3283d9938787811ba3f4d3308b254cad)

## References

- SC28-1883-0: TSO/E V2 REXX Reference (December 1988) — Primary specification
- SC28-1882: TSO/E V2 REXX User's Guide
- SC26-4358: SAA CPI Procedures Language Reference
- GC28-0684: MVS/370 System Programming Library: Supervisor

## License

MIT License, Copyright (c) 2026 Mike Großmann. See [LICENSE](LICENSE).
