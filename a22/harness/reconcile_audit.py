#!/usr/bin/env python3
"""Reconcile baseline kabi_audit_out against verified stock-4.14 and mainline-7.4
UAPI/ioctl/legacy/varlen indexes, producing audit_v3/ with strict non-guessing labels.
"""
import argparse
import collections
import json
import os
import re
import shutil
import subprocess

REGEX_PATH_RE = re.compile(r"[%*()\[\]?+^$]|\\.|\{\d|\.\*")

# Binary / subsystem path-affinity keywords used ONLY to break cross-subsystem ties
# (never to fabricate a macro that didn't match in the headers).
AFFINITY_RULES = [
    (r"(ccci|ril|emdlogger|mdlogger|md_monitor|at_distributor|terservice)", ("eccci", "ccci")),
    (r"(hwcomposer|libpq|libaal|disp|surfaceflinger|lpm)", ("video/mediatek", "mtkfb", "disp_svp", "drm", "fb")),
    (r"(libdrm|drm)", ("drm/", "uapi/drm")),
    (r"(libmali|libgles_mali|ged)", ("gpu/", "mali", "midgard", "bifrost", "ged")),
    (r"(libperfctl|perfctl|fpsgo|libpowerhal|powerhal)", ("performance/", "fpsgo", "perf_ioctl", "gpu/")),
    (r"(aee_aed|aedv)", ("aee/", "aed.h")),
    (r"(libion|ion)", ("ion",)),
    (r"(wmt|stp_dump|conn|wifi|wlan|wpa|hostapd)", ("connectivity/", "wmt", "wlan", "wireless", "nl80211")),
    (r"(fmradio|libfm)", ("fmradio", "fm_")),
    (r"(bluetooth|libbt|bt_)", ("bt", "bluetooth", "hci")),
    (r"(connfem)", ("connfem",)),
    (r"(mnld|gnss|gps)", ("gps", "gnss")),
    (r"(cam|isp|acdk|hal3a|imgsensor|seninf)", ("camera", "isp", "imgsensor", "v4l2", "media", "videodev")),
    (r"(audio|alsa|snd)", ("sound/", "asound")),
    (r"(bauth|goodix|fp|biometric)", ("goodix", "fingerprint", "biometric")),
    (r"(nfc|pn547|pn557|st21)", ("nfc", "pn547")),
    (r"(libsync|sync)", ("sync_file", "sw_sync")),
    (r"(apexd|vold|fsck|f2fs|e2fs|gsid|resize2fs)", ("dm-ioctl", "fs.h", "f2fs", "loop.h", "blk")),
    (r"(toybox|busybox|netd|ip|iptables|connfwexe)", ("sockios", "loop.h", "nbd.h", "termios", "if_tun")),
    (r"(battery|charger|lpm|healthd)", ("battery", "power_supply", "fb.h", "drm/")),
    (r"(sensor|grip|isg)", ("sensor", "input", "iio")),
    (r"(keymaster|gatekeeper|tee|tz|uree|mcDriver)", ("tee", "tz", "mobicore", "trustzone")),
    (r"(vcodec|codec|omx|vpud|mdp|jpeg)", ("vcodec", "mdp", "cmdq", "v4l2", "videodev", "ion")),
]


def load_jsonl(path):
    rows = []
    if not os.path.exists(path):
        return rows
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.strip()
            if s:
                rows.append(json.loads(s))
    return rows


def write_jsonl(path, rows):
    with open(path, "w", encoding="utf-8") as f:
        for r in rows:
            f.write(json.dumps(r, separators=(",", ":")) + "\n")


def load_symvers(path):
    syms = set()
    if not os.path.exists(path):
        return syms
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            parts = line.split("\t")
            if len(parts) >= 2:
                syms.add(parts[1].strip())
    return syms


def get_ko_undef_syms(ko_path):
    nm = shutil.which("llvm-nm") or shutil.which("nm")
    if not nm or not os.path.exists(ko_path):
        return None
    out = subprocess.run([nm, "-u", ko_path], capture_output=True, text=True)
    if out.returncode != 0:
        return None
    syms = []
    for line in out.stdout.splitlines():
        parts = line.strip().split()
        if len(parts) >= 2 and parts[0] == "U":
            syms.append(parts[1])
    return sorted(set(syms))


def affinity_score(binary_name, subsystem, cand_file):
    hay = f"{binary_name} {subsystem}".lower()
    cf = cand_file.lower()
    score = 0
    for pat, kws in AFFINITY_RULES:
        if re.search(pat, hay):
            for kw in kws:
                if kw in cf:
                    score += 10
    return score


def lookup_candidates(idx, dir_num, typ, nr, size, cmd_hex):
    out = []
    if cmd_hex and cmd_hex in idx["by_cmd"]:
        for i in idx["by_cmd"][cmd_hex]:
            out.append(idx["macros"][i])
    dtn = f"{dir_num}:{typ}:{nr}"
    if dtn in idx["by_dtn"]:
        for i in idx["by_dtn"][dtn]:
            m = idx["macros"][i]
            # Exact cmd_hex, varlen (e.g. EVIOCGNAME(len)), or unresolved header sizeof
            if m.get("is_varlen") or m["size"] is None or size is None or m["size"] == size:
                out.append(m)
    seen = {}
    for m in sorted(out, key=lambda x: (not x["is_uapi"], not x["is_vendor_drv"], x["file"])):
        seen.setdefault((m["macro"], m["file"]), m)
    return list(seen.values())


def lookup_dtn_only(idx, dir_num, typ, nr):
    dtn = f"{dir_num}:{typ}:{nr}"
    if dtn not in idx["by_dtn"]:
        return []
    seen = {}
    for i in idx["by_dtn"][dtn]:
        m = idx["macros"][i]
        seen.setdefault((m["macro"], m["file"]), m)
    return list(seen.values())


def short_cand(m):
    return {
        "macro": m["macro"],
        "cmd_hex": m.get("cmd_hex"),
        "size": m.get("size"),
        "size32": m.get("size32"),
        "size_source": m.get("size_source", "legacy_hex"),
        "compat32_diff": m.get("compat32_diff", False),
        "struct_arg": m.get("struct_arg", ""),
        "file": f"{m['file']}:{m['line']}",
        "is_uapi": m.get("is_uapi", False),
        "tree": m["tree"],
    }


def extract_fd_path_hint(rec):
    dis = rec.get("disasm_ctx") or []
    txt = "\n".join(dis) if isinstance(dis, list) else str(dis)
    m = re.search(r"(/dev/[A-Za-z0-9_.\-/]+)", txt)
    if m:
        return m.group(1), "disasm"
    return "", "none"


def reconcile_ioctl(rec, mainline, stock, elf_devs):
    cmd_hex = rec.get("cmd_hex")
    binary = rec.get("binary", "")
    subsys = rec.get("subsystem") or "other"
    base = {
        "binary": binary,
        "partition": rec.get("partition", ""),
        "subsystem": subsys,
        "boot_tier": rec.get("boot_tier", ""),
        "addr": rec.get("addr", ""),
        "func": rec.get("func", ""),
        "via": rec.get("via", ""),
        "cmd_hex": cmd_hex or "DYNAMIC",
        "dir": rec.get("dir", ""),
        "magic": rec.get("magic", ""),
        "nr": rec.get("nr"),
        "size": rec.get("size"),
        "audit_abi_class_unverified": rec.get("abi_class", ""),
        "audit_magic_hint_unverified": rec.get("magic_label", ""),
        "has_disasm": bool(rec.get("disasm_ctx")),
    }
    fd_path, fd_src = extract_fd_path_hint(rec)
    base["fd_path_hint"] = fd_path
    base["fd_path_source"] = fd_src
    base["elf_dev_hints"] = elf_devs.get(binary, [])[:4]

    if cmd_hex in (None, "DYNAMIC") or not str(cmd_hex).startswith("0x"):
        base["match_status"] = "UNRESOLVED_DYNAMIC"
        base["magic_hex"] = ""
        base["verified_match"] = ""
        base["candidates"] = []
        return base

    cmd = int(cmd_hex, 16)
    dir_num = (cmd >> 30) & 0x3
    size = (cmd >> 16) & 0x3FFF
    typ = (cmd >> 8) & 0xFF
    nr = cmd & 0xFF
    base["magic_hex"] = f"0x{typ:02x}"
    base["nr"] = nr
    base["size"] = size

    # 1. Legacy non-_IOC commands (upper 16 bits == 0): match ONLY verified plain-hex uapi defines
    if (cmd & 0xFFFF0000) == 0:
        ml = [mainline["legacy_cmds"][i] for i in mainline.get("legacy_by_cmd", {}).get(cmd_hex, [])]
        sl = [stock["legacy_cmds"][i] for i in stock.get("legacy_by_cmd", {}).get(cmd_hex, [])]
        # Deduplicate by macro name
        m_uniq = {x["macro"]: x for x in ml}
        if len(m_uniq) == 1:
            c = next(iter(m_uniq.values()))
            base["match_status"] = "MAINLINE_NATIVE"
            base["verified_match"] = f"{c['macro']} ({c['file']}:{c['line']})"
            base["candidates"] = [short_cand(c)]
            return base
        if len(m_uniq) > 1:
            scored = sorted(m_uniq.values(), key=lambda c: -affinity_score(binary, subsys, c["file"]))
            top_s = affinity_score(binary, subsys, scored[0]["file"])
            sec_s = affinity_score(binary, subsys, scored[1]["file"])
            if top_s > 0 and top_s > sec_s:
                c = scored[0]
                base["match_status"] = "MAINLINE_NATIVE"
                base["verified_match"] = f"{c['macro']} ({c['file']}:{c['line']})"
                base["candidates"] = [short_cand(x) for x in scored[:6]]
                return base
            base["match_status"] = "AMBIGUOUS_COLLISION"
            base["verified_match"] = ""
            base["candidates"] = [short_cand(x) for x in scored[:8]]
            return base
        if sl:
            s_uniq = {x["macro"]: x for x in sl}
            c = next(iter(s_uniq.values()))
            base["match_status"] = "STOCK_EXACT_MATCH" if len(s_uniq) == 1 else "AMBIGUOUS_COLLISION"
            base["verified_match"] = f"{c['macro']} ({c['file']}:{c['line']})" if len(s_uniq) == 1 else ""
            base["candidates"] = [short_cand(x) for x in list(s_uniq.values())[:8]]
            return base
        base["match_status"] = "UNKNOWN_PROPRIETARY"
        base["verified_match"] = ""
        base["candidates"] = []
        return base

    # 2. Standard _IOC commands
    m_cands = lookup_candidates(mainline, dir_num, typ, nr, size, cmd_hex)
    s_cands = lookup_candidates(stock, dir_num, typ, nr, size, cmd_hex)
    all_cands = m_cands + [c for c in s_cands if (c["macro"], c["file"]) not in {(x["macro"], x["file"]) for x in m_cands}]

    # Check if affinity unambiguously picks a single macro from exact matches
    if all_cands:
        # Prefer exact size/cmd_hex over unresolved size when tied
        scored = sorted(
            all_cands,
            key=lambda c: (
                affinity_score(binary, subsys, c["file"]),
                1 if c.get("cmd_hex") == cmd_hex else 0,
                1 if c.get("is_varlen") else 0,
                1 if c["is_uapi"] else 0,
                1 if c["tree"] == mainline["tree"] else 0,
            ),
            reverse=True,
        )
        # Collapse duplicate macro names
        uniq_names = []
        seen_names = set()
        for c in scored:
            if c["macro"] not in seen_names:
                seen_names.add(c["macro"])
                uniq_names.append(c)

        if len(uniq_names) == 1:
            c = uniq_names[0]
            base["match_status"] = "MAINLINE_NATIVE" if c["tree"] == mainline["tree"] else "STOCK_EXACT_MATCH"
            base["verified_match"] = f"{c['macro']} ({c['file']}:{c['line']})"
            base["candidates"] = [short_cand(c)]
            return base

        s0 = affinity_score(binary, subsys, uniq_names[0]["file"])
        s1 = affinity_score(binary, subsys, uniq_names[1]["file"])
        if s0 > 0 and s0 > s1:
            c = uniq_names[0]
            base["match_status"] = "MAINLINE_NATIVE" if c["tree"] == mainline["tree"] else "STOCK_EXACT_MATCH"
            base["verified_match"] = f"{c['macro']} ({c['file']}:{c['line']})"
            base["candidates"] = [short_cand(x) for x in uniq_names[:8]]
            return base

        base["match_status"] = "AMBIGUOUS_COLLISION"
        base["verified_match"] = ""
        base["candidates"] = [short_cand(x) for x in uniq_names[:10]]
        return base

    # 3. Real ABI mismatch check: same macro exists in BOTH mainline and stock with affinity > 0, diff size
    m_dtn = [c for c in lookup_dtn_only(mainline, dir_num, typ, nr) if c["size"] is not None and c["size"] != size]
    s_dtn = lookup_dtn_only(stock, dir_num, typ, nr)
    s_names = {c["macro"] for c in s_dtn}
    real_mm = [c for c in m_dtn if c["macro"] in s_names and affinity_score(binary, subsys, c["file"]) > 0]
    if real_mm:
        c = real_mm[0]
        base["match_status"] = "MAINLINE_ABI_MISMATCH"
        base["verified_match"] = f"{c['macro']} (mainline size={c['size']} vs call size={size})"
        base["candidates"] = [short_cand(x) for x in (real_mm + s_dtn)[:8]]
        return base

    base["match_status"] = "UNKNOWN_PROPRIETARY"
    base["verified_match"] = ""
    base["candidates"] = []
    return base


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--audit", required=True)
    ap.add_argument("--mainline-idx", required=True)
    ap.add_argument("--stock-idx", required=True)
    ap.add_argument("--symvers", required=True)
    ap.add_argument("--dump-root", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    mainline = json.load(open(args.mainline_idx, encoding="utf-8"))
    stock = json.load(open(args.stock_idx, encoding="utf-8"))

    # Per-ELF /dev/* hints from elves.jsonl
    elf_devs = {}
    elf_meta = {}
    for e in load_jsonl(os.path.join(args.audit, "jsonl/elves.jsonl")):
        p = e.get("path", "")
        devs = sorted({x for x in (e.get("kernel_paths") or []) if x.startswith("/dev/") and not REGEX_PATH_RE.search(x)})
        elf_devs[p] = devs
        elf_meta[p] = {"boot_tier": e.get("boot_tier", ""), "subsystem": e.get("subsystem", "")}

    raw_ioctls = load_jsonl(os.path.join(args.audit, "jsonl/ioctls_all.jsonl"))
    reconciled = [reconcile_ioctl(r, mainline, stock, elf_devs) for r in raw_ioctls]
    write_jsonl(os.path.join(args.out, "ioctls_reconciled.jsonl"), reconciled)

    status_counts = collections.Counter(r["match_status"] for r in reconciled)
    uniq_by_status = collections.defaultdict(set)
    for r in reconciled:
        uniq_by_status[r["match_status"]].add((r["subsystem"], r["cmd_hex"]))

    # Rank boot-critical ELFs by non-native ioctl sites
    elf_scores = collections.defaultdict(lambda: collections.Counter())
    for r in reconciled:
        ms = r["match_status"]
        elf_scores[r["binary"]][ms] += 1
        elf_scores[r["binary"]]["_total"] += 1
    ranked_elves = []
    for bn, cnt in elf_scores.items():
        em = elf_meta.get(bn, {})
        actionable = cnt["STOCK_EXACT_MATCH"] + cnt["MAINLINE_ABI_MISMATCH"] + cnt["UNKNOWN_PROPRIETARY"] + cnt["AMBIGUOUS_COLLISION"] + cnt["UNRESOLVED_DYNAMIC"]
        if actionable == 0:
            continue
        ranked_elves.append({
            "binary": bn,
            "boot_tier": em.get("boot_tier", ""),
            "subsystem": em.get("subsystem", ""),
            "actionable_sites": actionable,
            "stock_exact": cnt["STOCK_EXACT_MATCH"],
            "abi_mismatch": cnt["MAINLINE_ABI_MISMATCH"],
            "ambiguous": cnt["AMBIGUOUS_COLLISION"],
            "unknown": cnt["UNKNOWN_PROPRIETARY"],
            "dynamic": cnt["UNRESOLVED_DYNAMIC"],
            "native": cnt["MAINLINE_NATIVE"],
            "dev_hints": elf_devs.get(bn, [])[:5],
        })
    ranked_elves.sort(key=lambda x: (
        0 if x["boot_tier"].startswith("tier0") else 1 if x["boot_tier"].startswith("tier1") else 2,
        -x["actionable_sites"],
    ))
    json.dump(ranked_elves[:120], open(os.path.join(args.out, "boot_critical_elves.json"), "w", encoding="utf-8"), indent=1)

    # Separate concrete paths vs regex/printf noise
    real_paths, regex_paths = [], []
    for p in load_jsonl(os.path.join(args.audit, "jsonl/paths.jsonl")):
        if REGEX_PATH_RE.search(p.get("path", "")):
            regex_paths.append(p)
        else:
            real_paths.append(p)
    write_jsonl(os.path.join(args.out, "paths_real.jsonl"), real_paths)
    write_jsonl(os.path.join(args.out, "paths_regex_noise.jsonl"), regex_paths)

    # Stock .ko symbol diff against linux-mt6768/Module.symvers (full missing list kept!)
    symvers = load_symvers(args.symvers)
    dlkm = json.load(open(os.path.join(args.audit, "dlkm_modules_full.json"), encoding="utf-8"))
    ko_diff = []
    for m in (dlkm.get("modules", []) if isinstance(dlkm, dict) else dlkm):
        rel = m.get("path", "")
        full = os.path.join(args.dump_root, rel)
        undef = get_ko_undef_syms(full)
        if undef is None:
            ko_diff.append({"path": rel, "error": "llvm-nm failed or file missing"})
            continue
        present = [s for s in undef if s in symvers]
        missing = [s for s in undef if s not in symvers]
        ko_diff.append({
            "path": rel,
            "subsystem": m.get("subsystem", ""),
            "boot_tier": m.get("boot_tier", ""),
            "undef_total": len(undef),
            "present_in_74": len(present),
            "missing_in_74": len(missing),
            "missing_syms": missing,
        })
    json.dump(ko_diff, open(os.path.join(args.out, "ko_symbol_diff.json"), "w", encoding="utf-8"), indent=1)

    summary = {
        "source_audit": os.path.abspath(args.audit),
        "mainline_macros_indexed": mainline["macros_resolved"],
        "mainline_legacy_indexed": mainline["legacy_cmds_count"],
        "stock_macros_indexed": stock["macros_resolved"],
        "stock_legacy_indexed": stock["legacy_cmds_count"],
        "ioctls_total_sites": len(reconciled),
        "status_counts_sites": dict(status_counts),
        "status_counts_unique": {k: len(v) for k, v in uniq_by_status.items()},
        "paths_real": len(real_paths),
        "paths_regex_noise": len(regex_paths),
        "symvers_count": len(symvers),
        "ko_modules_diffed": len(ko_diff),
        "boot_critical_elves": len(ranked_elves),
    }
    json.dump(summary, open(os.path.join(args.out, "targets_summary.json"), "w", encoding="utf-8"), indent=2)
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
