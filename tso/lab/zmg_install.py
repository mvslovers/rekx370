#!/usr/bin/env python3
"""tso/lab/zmg_install.py - install ZMG0002 on the target, step by step.

    python3 tso/usermod.py --xmit                  # build/tso/ZMG0002.xmit
    python3 tso/lab/zmg_install.py upload          # RECEIVE USERMOD.ZMG0002
    python3 tso/lab/zmg_install.py job ZMG02CK     # any job member: check,
    python3 tso/lab/zmg_install.py job ZMG02BK     #   back up,
    python3 tso/lab/zmg_install.py job ZMG02RS     #   remove
    python3 tso/lab/zmg_install.py receive         # member $INSTALL:
                        # assemble, REJECT, RECEIVE, APPLY CHECK
    python3 tso/lab/zmg_install.py apply           # member ZMG02AP
    python3 tso/lab/zmg_install.py verify
    python3 tso/lab/zmg_install.py smp 'STATEMENT' # one SMP statement

The jobs are submitted from the members of USERMOD.ZMG0002 on the target,
as the XMIT delivered them, with the job card of the target. YOUR. in a
job (the backup library of ZMG02BK and ZMG02RS) becomes the target's HLQ.

What must be true first is in the cover letter (tso/usermod/ZMG0002.mcs).
MVS/CE 4.1.2 needs, after ZMG0001 (BREXX/370) is restored:

    python3 tso/lab/zmg_install.py smp 'APPLY SELECT(UY13431) .'
    python3 tso/lab/zmg_install.py smp 'ACCEPT GROUP(UY13431) .'

APPLY only, never ACCEPT ZMG0002. verify is the real test: a condition code
says the job ran, not that the right bytes landed. It compares the load
modules SMP built in SYS1.LPALIB and SYS1.CMDLIB byte for byte with the ones
tso/lmod_link.py testlib put into the test library, which tso/lab/exec_test.py
new-tmp ran. The first are assembled by IFOX00 on the target, the second
by as370 on the host, and the link-edit order is the same, so the two must
be identical.

Every step ends with 1 when its job did not end as expected, so that a
script can stop there.
"""
import re
import sys
from pathlib import Path

sys.path.insert(0, "mbt/scripts")
sys.path.insert(0, "tso")
from mbt.jcl import jobcard  # noqa: E402
import lmod_link as L  # noqa: E402

SYSMOD = "ZMG0002"
XMIT = Path("build/tso/ZMG0002.xmit")
PDS = "USERMOD.ZMG0002"
OUT = Path("build/tso/lab")

STEP = re.compile(r"IEF142I \S+ (.*?) - STEP WAS EXECUTED - "
                  r"COND CODE (\d{4})")


def job_ok(r, limit):
    """The job ended, ran all its steps, and none of them ended above
    limit. Only the REJECT of $INSTALL may: it ends with 12 when there is
    nothing to reject. ZMG02CK ends with 4 for a name that is not there."""
    sp = r.spool or ""
    steps = STEP.findall(sp)
    bad = [f"{name} ended with {code}" for name, code in steps
           if int(code) > (12 if name.split()[-1] == "REJ" else limit)]
    if r.status != "CC" or not steps:
        bad.append(f"job status {r.status}, {len(steps)} step(s) ran")
    if "IEF272I" in sp:
        bad.append("a step was not executed")
    for text in bad:
        print(f"!!! {r.jobid}: {text}")
    return not bad


def submit(c, cfg, name, body, out, widths=True, limit=0):
    """Run a job. Returns its spool and whether it ended as expected."""
    jcl = jobcard(name, cfg.jes_jobclass, cfg.jes_msgclass,
                  f"{SYSMOD} INSTALL") + body
    long = [l for l in jcl.splitlines() if l.startswith("//") and len(l) > 71]
    if long and widths:
        raise SystemExit("long cards: %r" % long)
    r = c.submit_jcl(jcl, timeout=900)
    sp = r.spool or ""
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / out).write_text(sp)
    print(f"{r.jobid} {r.status} rc={r.rc}  spool: {OUT / out}")
    return sp, job_ok(r, limit)


def smp(c, cfg, name, stmt, out):
    body = f"""
//SMP     EXEC SMPAPP
//HMASMP.LPALIB  DD DSN=SYS1.LPALIB,DISP=SHR
//HMASMP.CMDLIB  DD DSN=SYS1.CMDLIB,DISP=SHR
//HMASMP.AOST4   DD DSN=SYS1.AOST4,DISP=SHR
//HMASMP.SMPCNTL DD *
 {stmt}
/*
//
"""
    sp, ok = submit(c, cfg, name, body, out, limit=4)
    for line in sp.splitlines():
        if re.search(r"HMA\d{4}|^ZMG\d{4} |^MOD |IEW\d{3}[1-9]|IEF142I", line):
            print("  ", line.rstrip()[:120])
    return ok


LIBS = ("SYS1.CMDLIB", "SYS1.LPALIB")


def extents(c):
    """Extent counts. SYS1.CMDLIB is in the link list: a new extent stays
    invisible until the next IPL (JOB01330/01332 on MVSCE-LAB)."""
    out = {}
    for ds in LIBS:
        r = [x for x in c.list_datasets(ds) if x.get("dsname") == ds][0]
        out[ds] = int(r["extx"])
        print(f"  {ds}: {r['extx']} extent(s), {r.get('used')}% used")
    return out


def member_cards(c, member):
    """The cards of a member of USERMOD.ZMG0002 as they are on the target."""
    text = c.read_member(PDS, member)
    return [ln.rstrip() + "\n" for ln in text.splitlines()]


def member_job(c, cfg, member, name, out, limit=0):
    """Submit a job member of USERMOD.ZMG0002. Its JCL cards are checked
    by tso/usermod.py; the target's job card replaces the one in the
    member. Returns whether the job ended as expected."""
    cards = member_cards(c, member)
    if not cards[0].startswith("//ZMG02") or not cards[1].startswith("//  "):
        raise SystemExit(f"unexpected JOB card in {PDS}({member}): "
                         f"{cards[:2]!r}")
    body = "\n" + "".join(cards[2:]).replace("YOUR.", cfg.hlq + ".")
    sp, ok = submit(c, cfg, name, body, out, widths=False, limit=limit)
    for line in sp.splitlines():
        if re.search(r"HMA\d{4}|^ZMG\d{4} |^MOD |IEF142I|IEW\d{3}[1-9]|"
                     r"NO STATEMENTS FLAGGED|HIGHEST SEVERITY", line):
            print("  ", line.rstrip()[:120])
    return ok


def upload(c, cfg):
    """Upload the XMIT and RECEIVE it as USERMOD.ZMG0002 (a lab: an old
    library of that name is replaced)."""
    if not XMIT.exists():
        raise SystemExit(f"{XMIT} missing: run python3 tso/usermod.py --xmit")
    stage = f"{cfg.hlq}.ZMG0002.XMIT"
    for dsn in (stage, PDS):
        if c.dataset_exists(dsn):
            c.delete_dataset(dsn)
    c.create_dataset(stage, "PS", "FB", 80, 3120, ["TRK", 10, 5], "SYSDA")
    c.upload_binary(stage, XMIT.read_bytes())
    body = f"""
//RECV     EXEC PGM=IKJEFT01,REGION=4096K
//SYSTSPRT DD SYSOUT=*
//SYSTSIN  DD *
 RECEIVE INDSN('{stage}') -
   DATASET('{PDS}')
/*
//
"""
    sp, ok = submit(c, cfg, "ZMGUPLD", body, "zmg_upload.spool")
    for line in sp.splitlines():
        if re.search(r"IEF142I|IKJ|RECEIVE|Receive|restored", line):
            print("  ", line.rstrip()[:110])
    print("  members:", c.list_members(PDS))
    return ok


def verify(c, cfg):
    lmods = (("IKJEFT01", "SYS1.LPALIB"), ("EXEC", "SYS1.CMDLIB"))
    body = f"""
//SMPL    EXEC SMPAPP
//SMPCNTL  DD  *
 LIST CDS SYSMOD({SYSMOD}) .
 LIST CDS MOD(IKJEFT01,IKJEFTRX,IKJCT430,IKJCT437) .
 LIST CDS LMOD(IKJEFT01,EXEC) .
/*
"""
    for n, (name, lib) in enumerate(lmods):
        for step, dsn in ((f"SMPB{n}", lib), (f"TEST{n}", L.TESTLIB)):
            body += f"""//{step}    EXEC PGM=AMBLIST
//SYSPRINT DD SYSOUT=*
//SYSLIB   DD DSN={dsn},DISP=SHR
//SYSIN    DD *
 LISTLOAD OUTPUT=MODLIST,MEMBER={name}
/*
"""
    body += """//IDR     EXEC PGM=AMBLIST
//SYSPRINT DD SYSOUT=*
//LPA      DD DSN=SYS1.LPALIB,DISP=SHR
//CMD      DD DSN=SYS1.CMDLIB,DISP=SHR
//SYSIN    DD *
 LISTIDR OUTPUT=ALL,DDN=LPA,MEMBER=IKJEFT01
 LISTIDR OUTPUT=ALL,DDN=CMD,MEMBER=EXEC
/*
//
"""
    sp, ok = submit(c, cfg, "ZMGVRFY", body, "zmg_verify.spool")
    listing, idr = sp, ""
    k = sp.rfind("LISTIDR OUTPUT=ALL,DDN=LPA")
    if k >= 0:
        listing, idr = sp[:k], sp[k:]
    for line in listing.splitlines():
        if re.search(r"^ZMG\d{4}|^\s+STATUS |RMID|LKED CONTROL|^\s+(ORDER|ALIAS|"
                     r"ENTRY|SETCODE|INCLUDE)|SYSTEM LIBRARY", line):
            print("  ", line.rstrip()[:110])
    for line in idr.splitlines():
        if SYSMOD in line:
            print("   IDR:", " ".join(line.split())[:100])
    mods = {}
    for p in listing.split("MEMBER NAME")[1:]:
        mods.setdefault(p.split()[0], []).append(p)
    bad = 0 if ok else 1
    for name, _ in lmods:
        if len(mods.get(name, [])) != 2:
            print(f"  {name}: {len(mods.get(name, []))} AMBLIST listing(s),"
                  " need the SMP-built and the tested one: is the test"
                  f" library there (tso/lmod_link.py testlib"
                  f" {name.lower()})?")
            bad += 1
            continue
        smp_built, tested = mods[name]
        a, b = L.text_image(smp_built), L.text_image(tested)
        diff = [o for o in set(a) | set(b) if a.get(o) != b.get(o)]
        print(f"  {name}: SMP-built {L.cesd(smp_built)}")
        print(f"  {name}: tested    {L.cesd(tested)}")
        print(f"  {name}: {len(a)} vs {len(b)} bytes, {len(diff)} differ")
        bad += bool(diff) or not a
    print("VERIFY", "FAILED" if bad else "OK")
    return 1 if bad else 0


def do_upload(c, cfg):
    return 0 if upload(c, cfg) else 1


def do_receive(c, cfg):
    ok = member_job(c, cfg, "$INSTALL", "ZMGRECV", "zmg_receive.spool")
    members = [m if isinstance(m, str) else m.get("member")
               for m in c.list_members("SYS1.SMPPTS")]
    print(f"  SMPPTS({SYSMOD}) present: {SYSMOD in members}")
    return 0 if ok and SYSMOD in members else 1


def do_job(c, cfg):
    if len(sys.argv) < 3:
        raise SystemExit("job MEMBER (one of ZMG02CK, ZMG02BK, ZMG02RS, ...)")
    member = sys.argv[2]
    ok = member_job(c, cfg, member, f"ZMGJ{member[-4:]}",
                    f"zmg_{member}.spool", limit=4)
    return 0 if ok else 1


def do_apply(c, cfg):
    before = extents(c)
    ok = member_job(c, cfg, "ZMG02AP", "ZMGAPPLY", "zmg_apply.spool")
    after = extents(c)
    grew = [ds for ds in LIBS if after[ds] != before[ds]]
    for ds in LIBS:
        print(f"  {ds}: {before[ds]} -> {after[ds]} extent(s)")
    grew = [ds for ds in grew if ds != "SYS1.LPALIB"]
    for ds in grew:
        print(f"!!! {ds} grew a new extent. Link-list extents are fixed at "
              "IPL: a module written there fails LOAD with IEA703I 106-F "
              "until the next IPL.")
    return 0 if ok and not grew else 1


def do_smp(c, cfg):
    if len(sys.argv) < 3:
        raise SystemExit("smp 'STATEMENT .'")
    verb = sys.argv[2].split()[0]
    ok = smp(c, cfg, f"ZMG{verb[:5]}", sys.argv[2],
             f"zmg_{verb.lower()}.spool")
    return 0 if ok else 1


STEPS = {
    "upload": do_upload,
    "job": do_job,
    "receive": do_receive,
    "apply": do_apply,
    "verify": verify,
    "smp": do_smp,
}


def main():
    step = STEPS.get(sys.argv[1] if len(sys.argv) > 1 else "")
    if step is None:
        print(__doc__)
        return 2
    cfg, c = L.client()
    return step(c, cfg)


if __name__ == "__main__":
    sys.exit(main())
