#!/usr/bin/env python3
"""Slice only the exact matching stock-4.14 ioctl defs and audit_v3 entries
for a single subsystem, magic byte, or cmd_hex — so swarm workers NEVER read
whole kernel trees or ioctls_all.jsonl.

Usage:
  python3 harness/slice_ioctl.py --subsys gpu_mali_ged
  python3 harness/slice_ioctl.py --magic 0x49
  python3 harness/slice_ioctl.py --cmd 0x80044308
"""
import argparse
import collections
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
A22 = os.path.abspath(os.path.join(HERE, ".."))
RECON = os.path.join(A22, "tracker/audit_v3/ioctls_reconciled.jsonl")
STOCK_ROOT = os.path.join(A22, "ref/stock-4.14")
KSUN_CONN = "/home/zears/android/kernel/a22-ksun/drivers/misc/mediatek"


def read_excerpt(rel_file, line_no, ctx=4):
    if rel_file.startswith("@extra:"):
        # e.g. @extra:connectivity/common/...
        tail = rel_file[len("@extra:"):]
        full = os.path.join(KSUN_CONN, tail)
    else:
        full = os.path.join(STOCK_ROOT, rel_file)
    if not os.path.isfile(full):
        return None
    try:
        lines = open(full, encoding="utf-8", errors="replace").readlines()
    except OSError:
        return None
    lo = max(0, line_no - 1 - ctx)
    hi = min(len(lines), line_no + ctx)
    return "".join(f"{i + 1:5d}: {lines[i]}" for i in range(lo, hi))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--subsys", default="")
    ap.add_argument("--magic", default="")
    ap.add_argument("--cmd", default="")
    ap.add_argument("--out", default="")
    ap.add_argument("--limit", type=int, default=80)
    args = ap.parse_args()

    if not any((args.subsys, args.magic, args.cmd)):
        sys.exit("Pass at least one of --subsys, --magic, --cmd")
    if not os.path.exists(RECON):
        sys.exit(f"Missing {RECON}; run reconcile_audit.py first")

    mag_norm = f"0x{int(args.magic, 16):02x}" if args.magic else ""
    cmd_norm = f"0x{int(args.cmd, 16):08x}" if args.cmd else ""

    groups = collections.defaultdict(lambda: {"rec": None, "sites": 0, "bins": set()})
    with open(RECON, encoding="utf-8") as f:
        for line in f:
            r = json.loads(line)
            if args.subsys and r.get("subsystem") != args.subsys:
                continue
            if mag_norm and r.get("magic_hex") != mag_norm:
                continue
            if cmd_norm and r.get("cmd_hex") != cmd_norm:
                continue
            k = (r.get("subsystem"), r.get("cmd_hex"), r.get("match_status"))
            g = groups[k]
            if g["rec"] is None:
                g["rec"] = r
            g["sites"] += 1
            if r.get("binary"):
                g["bins"].add(os.path.basename(r["binary"]))

    tag = args.subsys or mag_norm or cmd_norm
    out_path = args.out or os.path.join(HERE, "slices", f"{tag.replace('/', '_')}.md")
    os.makedirs(os.path.dirname(out_path), exist_ok=True)

    ordered = sorted(groups.values(), key=lambda g: (-g["sites"], g["rec"]["cmd_hex"]))
    with open(out_path, "w", encoding="utf-8") as out:
        out.write(f"# Ioctl Slice: `{tag}` ({len(ordered)} unique commands)\n\n")
        for idx, g in enumerate(ordered[:args.limit]):
            r = g["rec"]
            out.write(f"## `{r['cmd_hex']}` — `{r['match_status']}` ({g['sites']} sites)\n")
            out.write(f"- Subsystem: `{r['subsystem']}` | Dir: `{r['dir']}` | Magic: `{r['magic_hex']}` | Nr: `{r['nr']}` | Size: `{r['size']}`\n")
            out.write(f"- Binaries: {', '.join(sorted(g['bins'])[:10])}\n")
            if r.get("verified_match"):
                out.write(f"- Verified match: `{r['verified_match']}`\n")
            for c in (r.get("candidates") or [])[:4]:
                out.write(f"- Candidate: `{c['macro']}` arg=`{c.get('struct_arg')}` size=`{c.get('size')}` size32=`{c.get('size32')}` compat32_diff=`{c.get('compat32_diff')}` ({c['tree']} `{c['file']}`)\n")
                if c["tree"] == "stock-4.14" and ":" in c["file"]:
                    rf, ln = c["file"].rsplit(":", 1)
                    if ln.isdigit():
                        ex = read_excerpt(rf, int(ln), ctx=3)
                        if ex:
                            out.write(f"```c\n{ex}```\n")
            out.write("\n")

    print(f"Wrote {out_path} ({min(len(ordered), args.limit)}/{len(ordered)} commands)")


if __name__ == "__main__":
    main()
