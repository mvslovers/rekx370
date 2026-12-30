# tso/ — REKX/370 in the TSO address space

Patched IBM TSO modules from MVS 3.8j and the test driver around them. They are
**not an mbt target**: mbt builds rexx370's own modules, while these are IBM
sources assembled against the MVS/CE macro libraries of the `mvs38src` project.

| File | What it is |
|---|---|
| `IKJEFT01.ASM` | The TMP, patched to call `IKJEFTRX` at start (the IBM source is `mvs38src/src/IKJEFT01.ASM`) |
| `IKJEFTRX.ASM` | Ours: loads IRXANCHR/IRXINIT, creates the default environment at logon and DELETEs IRXINIT again (#256) |
| `IKJCT430.ASM` | The EXEC command processor, patched to ask `IKJCT437` before treating a member as CLIST (the IBM source is `mvs38src/src/IKJCT430.ASM`) |
| `IKJCT437.ASM` | Ours: decides whether an implicitly invoked member is REXX, and runs it |
| `RXDRV.ASM` | Test driver: calls `IKJCT437` exactly as `IKJCT430` does, from a small load module |
| `lmod_link.py` | Links decks on MVS against the INSTALLED load module, the way SMP does: `reference` proves the IBM source reproduces it, `testlib` puts the patched modules into `REXX370.TSO.LINKLIB` |
| `lab/exec_test.py` | The EXEC language rules as a 27-case table: patched modules via STEPLIB, the IBM TMP, or what SMP installed |
| `lab/exec_args.py` | What an exec receives as its argument, implicit and explicit, against the z/OS results of MIKE-TODO round 7 (#331) |
| `lab/envorder.py`, `lab/envorder.c` | An older environment in a higher IRXANCHR slot, ECTENVBK empty: EXEC must run the exec in the newest environment (#349) |
| `usermod/ZMG0002.mcs`, `usermod.py` | The SMP4 usermod as a source library `USERMOD.ZMG0002`: cover letter and MCS, the four sources, five jobs; built into `build/tso/ZMG0002.xmit` and `.zip` |
| `jcl/ZMG02CK.jcl`, `ZMG02BK.jcl`, `ZMG02RS.jcl` | The jobs of that library that are not generated: check, back up, remove |
| `lab/zmg_install.py` | Install on a test system step by step, from the members of the library: upload, job, receive, apply, verify, smp |
| `lab/testlib_put.py` | Put rexx370 modules into the APF test library |
| `lab/cmdlib_compress.py` | Back up (IEBCOPY unload, reads every member), compress in place, restore, VTOC listing of SYS1.CMDLIB. **An IPL must follow a compress** (resident BLDL, IEABLD00) |
| `lab/region_ladder.py` | One job, one step per REGION, for `PGM=IRXJCL` and for `%exec` in a batch TMP: condition code, SYSTSPRT records, VIRT and the message that explains a failure, or `SILENT` (#258) |
| `lab/tsofg.py` | Drive one TSO foreground session through s3270 and log every screen (SAY on a terminal cannot be checked in batch) |
| `lab/rep_*.py` | The MVSCE-LAB repair of 2026-09-25 (TK5 level for IKJEFT01/06/SC), kept for the record |
| `TODO_IKJEFT01.md` | Part A (the TMP): build and link recipe, traps, measurements |
| `TODO_IKJCT437.md` | Part B (the classifier): state, measurements, traps |

## Build

```sh
tso/build.sh rxdrv       # RXDRV + IKJCT437 -> build/tso/RXDRV.xmit
tso/build.sh ikjeft01    # decks IKJEFT01.o, IKJEFTRX.o (+ IKJEFT01.orig.o)
tso/build.sh exec        # decks IKJCT430.o, IKJCT437.o (+ IKJCT430.orig.o)
```

The TSO load modules are not linked here, and the decks are for tests only.
The usermod ships the sources. Its jobs assemble them on the target with
IFOX00, and SMP link-edits the objects into the installed load module, so the
service already on it survives (KB `MVS-SMP-0004`). IFOX00 and as370 give the
same text, ESD and RLD for all four modules.

Needs `../mvs38src` (or `MVS38SRC=…`) for the pinned `as370` (else the one on
PATH is used) and the macro libraries. The script fails on any as370 diagnostic, not just on the exit
status, because as370 can write an object and exit 0 at severity 8.

## Test

```sh
python3 tso/rxdrv_test.py install    # WRITES SYS2.LINKLIB (RXDRV only)
python3 tso/rxdrv_test.py run        # batch TMP job, prints the C1..C9 trail
```

`install` backs up the old `RXDRV` and reports if `SYS2.LINKLIB` needed a new
extent. A member there is not loadable through the link list until the next IPL
(IEA703I 106-F, measured 2026-09-25).

```sh
python3 tso/lmod_link.py reference exec|ikjeft01   # IBM source == installed?
python3 tso/lmod_link.py testlib   exec|ikjeft01   # patched -> REXX370.TSO.LINKLIB
python3 tso/lab/exec_test.py new-tmp               # patched TMP + patched EXEC
python3 tso/lab/exec_test.py drop-tmp              # then: IBM TMP + patched EXEC
python3 tso/lab/exec_test.py ibm-tmp
```

`REXX370.TSO.LINKLIB` is APF-authorized and not in the link list. A batch TMP
with it as STEPLIB takes `IKJEFT01` and `EXEC` from there, ahead of the LPA and
`SYS1.CMDLIB`. Nobody else is affected.

## Install on a test system

```sh
python3 tso/usermod.py --xmit                    # needs xmit370
python3 tso/lab/zmg_install.py upload
python3 tso/lab/zmg_install.py job ZMG02CK       # read the listing
python3 tso/lab/zmg_install.py job ZMG02BK
python3 tso/lab/zmg_install.py receive
python3 tso/lab/zmg_install.py apply
python3 tso/lab/zmg_install.py verify            # against lmod_link.py testlib
                                                 # IPL with CLPA
python3 tso/lab/exec_test.py installed           # 27 of 27
python3 tso/lab/exec_args.py                     # 16 of 16
python3 tso/lab/envorder.py                      # needs cc370
```

What has to be true first (ZMG0001 gone, UY13431 on MVS/CE, an earlier
ZMG0002 RESTOREd) is in the cover letter, `usermod/ZMG0002.mcs`.

## Status

ZMG0002 is ready for REKX/370 1.0.0: `internals/ROADMAP.md`, entry
2026-12-29. History and traps: `TODO_IKJCT437.md`, `TODO_IKJEFT01.md`.
