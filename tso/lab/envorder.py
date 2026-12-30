#!/usr/bin/env python3
"""tso/lab/envorder.py - does EXEC take the newest environment? (#349)

    python3 tso/lab/envorder.py [STEPLIB.DSN]

Builds tso/lab/envorder.c, puts it into {HLQ}.RXT.LOAD and CALLs it in a
batch TMP. It leaves an older environment (address OLDENV) in a higher
IRXANCHR slot than a newer one (NEWENV), and an empty ECTENVBK. An exec
run by EXEC then says which of the two it got: it must be NEWENV.

Without STEPLIB the installed TMP and EXEC run; with the test library of
tso/lmod_link.py testlib the ones linked there. Needs REKX/370 in the
link list and cc370, as370 and ld370 on PATH.
"""
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, "mbt/scripts")
sys.path.insert(0, "tso")
from mbt.jcl import jobcard  # noqa: E402
import lmod_link as L  # noqa: E402

OUT = Path("build/tso/lab")
# The assembler stubs last: ld370 takes the module name from the first.
SOURCES = ("tso/lab/envorder.c", "src/irx#anch.c", "src/irx#svc.c",
           "test/trxcall.asm", "test/trxldc.asm")
RXENV = "/* REXX */\nsay 'RXENV' address()\nexit 0\n"


def build():
    """ENVORDER as mbt builds a test module: cc370, as370, ld370."""
    OUT.mkdir(parents=True, exist_ok=True)
    cc = shutil.which("cc370")
    if cc is None:
        raise SystemExit("cc370 not on PATH")
    lib = Path(cc).resolve().parent.parent / "cc370" / "lib"
    objs = []
    for src in SOURCES:
        obj = OUT / (Path(src).stem.replace("#", "") + ".o")
        cmd = (["as370"] if src.endswith(".asm") else
               ["cc370", "-std=gnu99", "-O1", "-Wall", "-Werror",
                "-Iinclude", "-Itest", "-c"])
        subprocess.run([*cmd, "-o", str(obj), src], check=True)
        objs.append(str(obj))
    subprocess.run(["ld370", f"-L{lib}", "--norent", "--noreus",
                    "-e", "@@CRT0", *objs, str(lib / "libcc370rt.a"), "-lc",
                    "-iebcopy", "-o", str(OUT / "ENVORDER")], check=True)
    subprocess.run(["ld370", "--pack",
                    f"ENVORDER={OUT / 'ENVORDER.iebcopy'}", "-o",
                    str(OUT / "ENVORDER"), "-xmit"], check=True)
    return (OUT / "ENVORDER.xmit").read_bytes()


def main():
    if any(a.startswith("-") for a in sys.argv[1:]):
        print(__doc__)
        return 2
    steplib = sys.argv[1] if len(sys.argv) > 1 else ""
    cfg, c = L.client()
    load, stage = f"{cfg.hlq}.RXT.LOAD", f"{cfg.hlq}.RXT.LOAD.XMIT"
    execs = f"{cfg.hlq}.RXT.NEST"
    data = build()
    for ds in (load, stage):
        if c.dataset_exists(ds):
            c.delete_dataset(ds)
    c.create_dataset(stage, "PS", "FB", 80, 3120, ["TRK", 10, 5], "SYSDA")
    c.upload_binary(stage, data)
    if not c.dataset_exists(execs):
        c.create_dataset(execs, "PO", "FB", 80, 3120, ["TRK", 5, 5, 5],
                         "SYSDA")
    c.write_member(execs, "RXENV", RXENV)
    lib = f"//STEPLIB  DD  DSN={steplib},DISP=SHR\n" if steplib else ""
    jcl = jobcard("ENVORDER", cfg.jes_jobclass, cfg.jes_msgclass,
                  "NEWEST ENVIRONMENT") + f"""
//RECV     EXEC PGM=IKJEFT01,REGION=4096K
//SYSTSPRT DD  SYSOUT=*
//SYSTSIN  DD  *
 RECEIVE INDSN('{stage}') DATASET('{load}')
/*
//TMP      EXEC PGM=IKJEFT01,REGION=7168K
{lib}//SYSEXEC  DD  DSN={execs},DISP=SHR
//SYSTSPRT DD  SYSOUT=*
//SYSPRINT DD  SYSOUT=*
//SYSTERM  DD  SYSOUT=*
//SYSTSIN  DD  *
 %RXENV
 CALL '{load}(ENVORDER)'
 %RXENV
/*
//
"""
    r = c.submit_jcl(jcl, timeout=300)
    sp = r.spool or ""
    (OUT / "envorder.spool").write_text(sp)
    print(f"{r.jobid} {r.status} rc={r.rc}  spool: {OUT}/envorder.spool")
    for line in re.findall(r"^ ?(ENVORDER (?:OLD|FAIL).*|RXENV .*)$", sp,
                           re.M):
        print("  ", line.rstrip())
    said = re.findall(r"^ ?RXENV (\S+)", sp, re.M)
    ok = "ENVORDER OLDENV slot" in sp and said[1:] == ["NEWENV"]
    print("PASS" if ok else "FAIL",
          " the exec runs in the newest environment")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
