#!/usr/bin/env python3
"""Generate a full, interactive, single-file AnyPS5-style ABI progress tracker:
  tracker/full_audit.json
  tracker/progress.json
  tracker/progress.svg
  tracker/history.json
  tracker/PROGRESS.html
  tracker/history.html
  tracker/audit_nodes.txt

Usage: python3 tracker/abi_tracker.py [--kernel ../..] [--no-history]
"""
import argparse
import collections
import csv
import datetime
import fnmatch
import html
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
A22_DIR = os.path.abspath(os.path.join(HERE, ".."))

STATES = ["NATIVE", "SHIMMED", "STUBBED", "IGNORED", "MISSING"]
DONE = {"NATIVE", "SHIMMED", "IGNORED"}
COLORS = {
    "NATIVE": "#2ea043",
    "SHIMMED": "#3fb9a0",
    "STUBBED": "#d29922",
    "IGNORED": "#8b949e",
    "MISSING": "#6e7681",
}
MATCH_COLORS = {
    "MAINLINE_NATIVE": "#1a7f37",
    "MAINLINE_ABI_MISMATCH": "#cf222e",
    "STOCK_EXACT_MATCH": "#0969da",
    "AMBIGUOUS_COLLISION": "#9a6700",
    "UNKNOWN_PROPRIETARY": "#57606a",
    "UNRESOLVED_DYNAMIC": "#8250df",
}
MATCH_ORDER = [
    "MAINLINE_ABI_MISMATCH",
    "STOCK_EXACT_MATCH",
    "AMBIGUOUS_COLLISION",
    "UNKNOWN_PROPRIETARY",
    "MAINLINE_NATIVE",
    "UNRESOLVED_DYNAMIC",
]

PHASES = [
    (0, "Bench & baseline", "abi_tracker.py runs; mtk_shim_core.ko hot-loads/unloads on the phone"),
    (1, "Core userspace", "stock init + servicemanager/hwservicemanager/vndservicemanager/logd stay up in Alpine container"),
    (2, "Memory & graphics", "SurfaceFlinger + stock hwcomposer/libGLES_mali init; boot animation renders"),
    (3, "Interactive One UI", "sys.boot_completed=1, launcher responds to touch"),
    (4, "Radios & comms", "Wi-Fi connects, BT pairs, modem registers SIM"),
    (5, "Boss fights & native boot", "codecs, camera, TEE; cold boot to One UI with clean SELinux audit"),
]

SUBSYS_PHASE = {
    "core_android_ipc": 1,
    "storage_efs_vold": 1,
    "other": 1,
    "display_hwc_drm": 2,
    "gpu_mali_ged": 2,
    "tee_crypto_samsung": 3,
    "sensors_input_haptics": 3,
    "power_thermal_battery": 3,
    "audio_alsa": 3,
    "wifi_bt_conninfra": 4,
    "modem_ccci_ril": 4,
    "video_codec_mdp": 5,
    "camera_isp": 5,
    "factory_test_bloat": 5,
}

PRIMARY_NODE_RE = re.compile(
    r"^(/dev/[A-Za-z0-9_.\-/]+|/sys/kernel/ccci/[A-Za-z0-9_]+|"
    r"/sys/wifi/[A-Za-z0-9_]+|/proc/ged|/proc/driver/[A-Za-z0-9_]+)$"
)


def jl(path):
    if not os.path.exists(path):
        return
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.strip()
            if s:
                yield json.loads(s)


def read_tsv(path):
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8", errors="replace", newline="") as f:
        return list(csv.DictReader(f, delimiter="\t"))


def fmt_magic(raw_magic, cmd_hex):
    if cmd_hex and cmd_hex.startswith("0x"):
        try:
            typ = (int(cmd_hex, 16) >> 8) & 0xFF
            ch = f" '{chr(typ)}'" if 0x20 <= typ <= 0x7E else ""
            return f"0x{typ:02x}{ch}"
        except ValueError:
            pass
    return str(raw_magic or "?")


def load_live_abi(path):
    live = {}
    if not os.path.exists(path):
        return live
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            parts = line.strip().split(" ", 1)
            if len(parts) == 2 and parts[0] in ("PRESENT", "ABSENT"):
                live[parts[1]] = parts[0]
    return live


def load_kernel_cfg(kdir):
    cfg = {}
    p = os.path.join(kdir, ".config")
    if os.path.exists(p):
        with open(p, encoding="utf-8", errors="replace") as f:
            for line in f:
                s = line.strip()
                m = re.match(r"^(CONFIG_[A-Z0-9_]+)=(.*)$", s)
                if m:
                    cfg[m.group(1)] = m.group(2)
                elif s.startswith("# CONFIG_") and s.endswith(" is not set"):
                    cfg[s.split()[1]] = "n"
    return cfg


def scan_workspace_modules():
    """Live snapshot of a22/shims/* and a22/ext-modules/*."""
    mods = []
    kbuild_p = os.path.join(A22_DIR, "shims", "Kbuild")
    kbuild_txt = open(kbuild_p, encoding="utf-8", errors="replace").read() if os.path.exists(kbuild_p) else ""
    active_dirs = set(re.findall(r"^\s*obj-m\s*\+=\s*([A-Za-z0-9_.\-]+)/", kbuild_txt, re.M))

    for group in ("shims", "ext-modules"):
        base = os.path.join(A22_DIR, group)
        if not os.path.isdir(base):
            continue
        for name in sorted(os.listdir(base)):
            dp = os.path.join(base, name)
            if not os.path.isdir(dp) or name == "include":
                continue
            c_files = sorted(f for f in os.listdir(dp) if f.endswith(".c"))
            ko_files = sorted(f for f in os.listdir(dp) if f.endswith(".ko"))
            ko_info = []
            for kf in ko_files:
                st = os.stat(os.path.join(dp, kf))
                ts = datetime.datetime.fromtimestamp(st.st_mtime, datetime.timezone.utc).strftime("%Y-%m-%d %H:%M")
                ko_info.append(f"{kf} ({st.st_size // 1024}K, {ts})")
            status = "BUILT" if ko_files else ("ACTIVE" if name in active_dirs else ("SOURCE" if c_files else "EMPTY"))
            mods.append({
                "group": group,
                "name": name,
                "kbuild": "enabled" if name in active_dirs else ("n/a" if group == "ext-modules" else "commented"),
                "c_files": c_files,
                "ko_info": ko_info,
                "status": status,
            })
    return mods


def collect(audit, audit_v3):
    items = {}
    dynamic_ioctls = []
    all_real_paths = []
    regex_paths = []
    ko_sym_diff = {}
    boot_elves = []
    v3_summary = None

    def add(iid, kind, subsys, label, **kw):
        if iid not in items:
            items[iid] = {
                "id": iid,
                "kind": kind,
                "subsystem": subsys or "other",
                "label": label,
                **kw,
            }
        return items[iid]

    has_v3 = audit_v3 and os.path.exists(os.path.join(audit_v3, "ioctls_reconciled.jsonl"))
    if has_v3:
        sp = os.path.join(audit_v3, "targets_summary.json")
        if os.path.exists(sp):
            v3_summary = json.load(open(sp, encoding="utf-8"))
        kp = os.path.join(audit_v3, "ko_symbol_diff.json")
        if os.path.exists(kp):
            for entry in json.load(open(kp, encoding="utf-8")):
                if entry.get("path"):
                    ko_sym_diff[entry["path"]] = entry
        bp = os.path.join(audit_v3, "boot_critical_elves.json")
        if os.path.exists(bp):
            boot_elves = json.load(open(bp, encoding="utf-8"))

        for r in jl(os.path.join(audit_v3, "ioctls_reconciled.jsonl")):
            sub = r.get("subsystem") or "other"
            cmd_hex = r.get("cmd_hex")
            mstatus = r.get("match_status", "UNKNOWN_PROPRIETARY")
            if mstatus == "UNRESOLVED_DYNAMIC" or cmd_hex in (None, "DYNAMIC"):
                dynamic_ioctls.append({
                    "binary": r.get("binary", ""),
                    "partition": r.get("partition", ""),
                    "subsystem": sub,
                    "boot_tier": r.get("boot_tier", ""),
                    "addr": r.get("addr", ""),
                    "func": r.get("func", ""),
                    "via": r.get("via", ""),
                    "has_disasm": bool(r.get("has_disasm")),
                })
                continue
            verified = mstatus in ("MAINLINE_NATIVE", "MAINLINE_ABI_MISMATCH", "STOCK_EXACT_MATCH")
            magic_disp = fmt_magic(r.get("magic"), cmd_hex)
            cands = r.get("candidates") or []
            top = cands[0] if cands else {}
            iid = f"ioctl:{sub}:{r.get('magic')}:{cmd_hex}"
            it = add(
                iid,
                "ioctl",
                sub,
                cmd_hex,
                cmd_hex=cmd_hex,
                magic=r.get("magic"),
                magic_disp=magic_disp,
                dir=r.get("dir", ""),
                nr=r.get("nr"),
                size=r.get("size"),
                boot_tier=r.get("boot_tier", ""),
                abi_class=r.get("audit_abi_class_unverified") or "unknown",
                heuristic_label=r.get("audit_magic_hint_unverified") or "",
                match_status=mstatus,
                kernel_match=r.get("verified_match") or "",
                struct_arg=top.get("struct_arg", "") if verified else "",
                size32=top.get("size32") if verified else None,
                compat32_diff=bool(top.get("compat32_diff")) if verified else False,
                candidates=cands,
                fd_path_hint=r.get("fd_path_hint") or "",
                elf_dev_hints=r.get("elf_dev_hints") or [],
                verified=verified,
                call_sites=0,
                binaries=[],
            )
            it["call_sites"] += 1
            bn = r.get("binary", "")
            if bn and bn not in it["binaries"]:
                it["binaries"].append(bn)
            # Keep strongest mismatch / boot tier across sites
            if mstatus == "MAINLINE_ABI_MISMATCH":
                it["match_status"] = mstatus
                it["kernel_match"] = r.get("verified_match") or it["kernel_match"]
            if r.get("boot_tier", "").startswith("tier0"):
                it["boot_tier"] = r["boot_tier"]
    else:
        for r in jl(os.path.join(audit, "jsonl/ioctls_proprietary.jsonl")):
            sub = r.get("subsystem") or "other"
            cmd_hex = r.get("cmd_hex")
            if cmd_hex in (None, "DYNAMIC"):
                dynamic_ioctls.append({
                    "binary": r.get("binary", ""),
                    "partition": r.get("partition", ""),
                    "subsystem": sub,
                    "boot_tier": r.get("boot_tier", ""),
                    "addr": r.get("addr", ""),
                    "func": r.get("func", ""),
                    "via": r.get("via", ""),
                    "has_disasm": bool(r.get("disasm_ctx")),
                })
                continue
            magic_disp = fmt_magic(r.get("magic"), cmd_hex)
            iid = f"ioctl:{sub}:{r.get('magic')}:{cmd_hex}"
            it = add(
                iid, "ioctl", sub, cmd_hex,
                cmd_hex=cmd_hex, magic=r.get("magic"), magic_disp=magic_disp,
                dir=r.get("dir", ""), nr=r.get("nr"), size=r.get("size"),
                boot_tier=r.get("boot_tier", ""),
                abi_class=r.get("abi_class") or "unknown",
                heuristic_label=r.get("magic_label") or "",
                match_status="UNKNOWN_PROPRIETARY", kernel_match="",
                struct_arg="", size32=None, compat32_diff=False,
                candidates=[], fd_path_hint="", elf_dev_hints=[],
                verified=False, call_sites=0, binaries=[],
            )
            it["call_sites"] += 1
            bn = r.get("binary", "")
            if bn and bn not in it["binaries"]:
                it["binaries"].append(bn)

    # Paths: track primary runtime nodes in denominator; expose ALL concrete paths in full tracker
    real_p = os.path.join(audit_v3, "paths_real.jsonl") if audit_v3 else ""
    node_src = real_p if (real_p and os.path.exists(real_p)) else os.path.join(audit, "jsonl/paths.jsonl")
    for r in jl(node_src):
        p = r.get("path", "")
        all_real_paths.append(r)
        if PRIMARY_NODE_RE.match(p):
            add(f"node:{p}", "node", r.get("subsystem"), p,
                sources=r.get("sources") or [], on_live_mainline=r.get("on_live_mainline"))
    if audit_v3 and os.path.exists(os.path.join(audit_v3, "paths_regex_noise.jsonl")):
        regex_paths = list(jl(os.path.join(audit_v3, "paths_regex_noise.jsonl")))

    # Out-of-tree .ko modules (full missing symbols list)
    summ = json.load(open(os.path.join(audit, "summary.json"), encoding="utf-8"))
    dlkm_full = {}
    dlkm_path = os.path.join(audit, "dlkm_modules_full.json")
    if os.path.exists(dlkm_path):
        df = json.load(open(dlkm_path, encoding="utf-8"))
        for m in df.get("modules", []) if isinstance(df, dict) else df:
            if isinstance(m, dict) and m.get("path"):
                dlkm_full[m["path"]] = m
    for m in summ.get("dlkm_modules", []) or []:
        if isinstance(m, dict):
            path = m.get("path") or m.get("name") or ""
            meta = dlkm_full.get(path, m)
            kd = ko_sym_diff.get(path, {})
            add(
                f"ko:{path}", "ko", meta.get("subsystem") or "wifi_bt_conninfra", os.path.basename(path),
                ko_path=path, boot_tier=meta.get("boot_tier", ""),
                vermagic=", ".join(meta.get("vermagic") or []),
                undefined_syms=kd.get("undef_total", meta.get("undefined_syms", m.get("undefined_syms", 0))),
                present_in_74=kd.get("present_in_74"),
                missing_in_74=kd.get("missing_in_74"),
                missing_syms=kd.get("missing_syms") or [],
            )

    # Landmines
    for l in summ.get("landmines", []) or []:
        if isinstance(l, dict):
            lid = l.get("id", "")
            add(
                f"landmine:{lid}", "landmine", "other", lid,
                severity=l.get("severity", ""), status=l.get("status", ""),
                summary=l.get("summary", ""), mitigation=l.get("mitigation", ""),
                examples=l.get("examples") or [],
            )

    # Kconfig fragment
    frag = os.path.join(audit, "kconfig_fragment.config")
    if os.path.exists(frag):
        reason = ""
        for line in open(frag, encoding="utf-8", errors="replace"):
            s = line.strip()
            if s.startswith("# ") and not s.startswith("# CONFIG_"):
                reason = s[2:].strip()
                continue
            m = re.match(r"^(CONFIG_[A-Z0-9_]+)=(.*)$", s)
            if m:
                add(f"kconfig:{m.group(1)}", "kconfig", "core_android_ipc", m.group(1),
                    cfg=m.group(1), expected=m.group(2), reason=reason)
                reason = ""

    extras = {
        "dynamic_ioctls": dynamic_ioctls,
        "all_real_paths": all_real_paths,
        "regex_paths": regex_paths,
        "boot_elves": boot_elves,
        "v3_summary": v3_summary,
        "vintf_hals": read_tsv(os.path.join(audit, "tables/vintf_hals.tsv")),
        "androidboot_args": read_tsv(os.path.join(audit, "tables/androidboot_args.tsv")),
        "init_sysfs_writes": read_tsv(os.path.join(audit, "tables/init_sysfs_writes.tsv")),
        "init_services": list(jl(os.path.join(audit, "jsonl/init_services.jsonl"))),
        "totals": summ.get("totals", {}),
        "device": summ.get("device", {}),
    }
    return items, extras


def resolve(items, state, cfg, live):
    rules = state.get("rules", [])
    explicit = state.get("items", {})
    for it in items.values():
        st, note = "MISSING", ""
        if it["kind"] == "kconfig":
            v = cfg.get(it["cfg"])
            it["live_cfg"] = v or "(unset)"
            if v in ("y", "m") or (it.get("expected", "").startswith('"') and v == it["expected"]):
                st, note = "NATIVE", f".config: {it['cfg']}={v}"
            else:
                st, note = "MISSING", f".config: {it['cfg']}={v or 'unset'} (want {it.get('expected')})"
        else:
            if it["kind"] == "ioctl" and it.get("match_status") == "MAINLINE_NATIVE":
                st, note = "NATIVE", it.get("kernel_match", "")
            for r in rules:
                if fnmatch.fnmatchcase(it["id"], r["match"]):
                    if it["kind"] == "ioctl" and it.get("match_status") == "MAINLINE_NATIVE" and r["state"] == "STUBBED":
                        continue
                    st, note = r["state"], r.get("note", "")
                    break
        if it["id"] in explicit:
            e = explicit[it["id"]]
            st, note = e["state"], e.get("note", note)
        if it["kind"] == "node" and it["label"] in live:
            it["live_status"] = live[it["label"]]
        it["state"] = st
        it["note"] = note
        it["phase"] = SUBSYS_PHASE.get(it["subsystem"], 1)
        if it["kind"] == "ko":
            it["phase"] = 4


def tally(items, key):
    t = collections.defaultdict(collections.Counter)
    for it in items:
        t[key(it)][it["state"]] += 1
    return t


def pct(c):
    tot = sum(c.values())
    return (100.0 * sum(c[s] for s in DONE) / tot) if tot else 0.0


def esc(x):
    return html.escape(str(x if x is not None else ""))


def svg_bar(c, width=1140, h=26):
    tot = sum(c.values()) or 1
    x = 0.0
    parts = []
    for s in STATES:
        w = width * c[s] / tot
        if w > 0:
            parts.append(
                f'<rect x="{x:.2f}" y="0" width="{w:.2f}" height="{h}" fill="{COLORS[s]}">'
                f'<title>{s}: {c[s]} ({100.0 * c[s] / tot:.1f}%)</title></rect>'
            )
            x += w
    legend, lx = [], 0
    for s in STATES:
        legend.append(
            f'<rect x="{lx}" y="{h + 8}" width="10" height="10" fill="{COLORS[s]}"/>'
            f'<text x="{lx + 14}" y="{h + 17}" font-size="12" font-family="sans-serif">'
            f'{s} {c[s]} ({100.0 * c[s] / tot:.1f}%)</text>'
        )
        lx += 180
    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{h + 26}" '
        f'viewBox="0 0 {width} {h + 26}">{"".join(parts)}{"".join(legend)}</svg>'
    )


def svg_history(hist, width=420, height=70):
    if not hist:
        return ""
    pts = hist[-30:]
    if len(pts) == 1:
        y = height - 10 - (pts[0]["percent"] / 100.0) * (height - 20)
        return (
            f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
            f'viewBox="0 0 {width} {height}" style="border:1px solid #d0d7de;background:#f6f8fa">'
            f'<circle cx="{width // 2}" cy="{y:.1f}" r="3.5" fill="#2ea043"/>'
            f'<text x="{width // 2 + 8}" y="{y + 4:.1f}" font-size="11" font-family="sans-serif">'
            f'{esc(pts[0]["date"])}: {pts[0]["percent"]:.2f}%</text></svg>'
        )
    coords = []
    for i, p in enumerate(pts):
        x = 12 + i * (width - 24) / (len(pts) - 1)
        y = height - 12 - (p["percent"] / 100.0) * (height - 24)
        coords.append(f"{x:.1f},{y:.1f}")
    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}" style="border:1px solid #d0d7de;background:#f6f8fa">'
        f'<polyline fill="none" stroke="#2ea043" stroke-width="2" points="{" ".join(coords)}"/>'
        f'<text x="8" y="13" font-size="10" font-family="sans-serif" fill="#57606a">'
        f'{esc(pts[0]["date"])} ({pts[0]["percent"]:.1f}%) → {esc(pts[-1]["date"])} ({pts[-1]["percent"]:.1f}%)</text></svg>'
    )


def mini_bar(c, w=110):
    tot = sum(c.values()) or 1
    segs = []
    for s in ("NATIVE", "SHIMMED", "IGNORED", "STUBBED"):
        if c[s]:
            segs.append(f'<i style="width:{100.0 * c[s] / tot:.2f}%;background:{COLORS[s]};display:inline-block"></i>')
    return f'<div class="bar" style="min-width:{w}px">{"".join(segs)}</div>'


def state_cell(st):
    return f'<td class="l st-{esc(st)}" style="color:{COLORS.get(st, "#333")};font-weight:bold">{esc(st)}</td>'


def row(cells, attrs=""):
    return f"<tr{attrs}>" + "".join(cells) + "</tr>\n"


def table_by(title_col, t, order=None, click_attr=None):
    keys = order or sorted(t, key=lambda k: (pct(t[k]), str(k)))
    out = [
        f"<table>\n<tr><th class='l'>{esc(title_col)}</th><th>Bar</th><th>Done</th>"
        "<th>Stubbed</th><th>Missing</th><th>Ignored</th><th>Total</th><th>%</th></tr>\n"
    ]
    for k in keys:
        c = t[k]
        tot = sum(c.values())
        done = sum(c[s] for s in DONE)
        if click_attr:
            lbl = f"<a href='#' onclick=\"return jumpFilter('{click_attr}','{esc(k)}')\">{esc(k)}</a>"
        else:
            lbl = esc(k)
        out.append(row([
            f"<td class='l'>{lbl}</td>",
            f"<td>{mini_bar(c)}</td>",
            f"<td>{done}</td>",
            f"<td>{c['STUBBED']}</td>",
            f"<td>{c['MISSING']}</td>",
            f"<td>{c['IGNORED']}</td>",
            f"<td>{tot}</td>",
            f"<td>{round(pct(c))}%</td>",
        ]))
    tot = sum((c for c in t.values()), collections.Counter())
    out.append(row([
        "<th class='l'>Total</th>",
        f"<td>{mini_bar(tot)}</td>",
        f"<th>{sum(tot[s] for s in DONE)}</th>",
        f"<th>{tot['STUBBED']}</th>",
        f"<th>{tot['MISSING']}</th>",
        f"<th>{tot['IGNORED']}</th>",
        f"<th>{sum(tot.values())}</th>",
        f"<th>{pct(tot):.2f}%</th>",
    ]))
    out.append("</table>\n")
    return "".join(out)


def bars(t, limit=25):
    ms = sorted(
        ((c["MISSING"] + c["STUBBED"], c["MISSING"], c["STUBBED"], k)
         for k, c in t.items() if c["MISSING"] + c["STUBBED"]),
        reverse=True,
    )[:limit]
    if not ms:
        return "<p>Nothing outstanding.</p>\n"
    top = ms[0][0] or 1
    out = ["<table>\n"]
    for n, miss, stub, k in ms:
        pm, ps = 100.0 * miss / top, 100.0 * stub / top
        out.append(
            f'<tr><td class="l">{esc(k)}</td>'
            f'<td><div class="bar" style="background:#eee">'
            f'<i style="width:{ps:.2f}%;background:{COLORS["STUBBED"]};display:inline-block"></i>'
            f'<i style="width:{pm:.2f}%;background:{COLORS["MISSING"]};display:inline-block"></i>'
            f'</div></td><td class="n">{n}</td></tr>\n'
        )
    out.append("</table>\n")
    return "".join(out)


CSS = (
    "body{font-family:system-ui,-apple-system,sans-serif;max-width:1320px;margin:auto;padding:14px;font-size:12.5px;line-height:1.38;color:#1f2328}"
    "img,svg{max-width:100%}"
    "h1{margin:4px 0 8px}h2{margin:18px 0 6px;border-bottom:1px solid #d0d7de;padding-bottom:3px}h3{margin:12px 0 4px}"
    "code{background:#f4f5f7;padding:0 3px;border-radius:2px;font-size:11.5px}"
    "a{color:#0969da;text-decoration:none}a:hover{text-decoration:underline}"
    ".bar{background:#6e7681;width:100%;min-width:100px;height:11px;white-space:nowrap;overflow:hidden}"
    ".bar i{height:11px}"
    "td.n{text-align:right}td.l,th.l{text-align:left}"
    ".cols{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1fr);gap:20px}"
    ".cols table{width:100%}"
    "@media(max-width:900px){.cols{grid-template-columns:minmax(0,1fr)}th,td{overflow-wrap:anywhere}}"
    "table{border-collapse:collapse;width:100%;margin-bottom:8px}"
    "th,td{border:1px solid #d0d7de;padding:2px 6px;vertical-align:top}"
    "th{background:#f6f8fa;position:sticky;top:0}"
    "td+td,th+th{text-align:right}"
    "details{margin:5px 0;border:1px solid #d0d7de;padding:4px 8px;background:#fff;border-radius:3px}"
    "summary{cursor:pointer;font-weight:600;padding:2px 0}"
    ".muted{color:#57606a;font-size:11.5px}"
    ".banner{background:#dafbe1;border:1px solid #2da44e;padding:6px 10px;margin:8px 0;border-radius:3px}"
    ".warn{background:#fff8c5;border:1px solid #d4a72c;padding:6px 10px;margin:8px 0;border-radius:3px}"
    ".kv{display:flex;flex-wrap:wrap;gap:8px;margin:8px 0}"
    ".kv span{border:1px solid #d0d7de;padding:3px 8px;background:#f6f8fa;border-radius:3px}"
    ".toolbar{position:sticky;top:0;z-index:20;background:#f6f8fa;border:1px solid #d0d7de;padding:8px;margin:10px 0;display:flex;flex-wrap:wrap;gap:8px;align-items:center;border-radius:3px}"
    ".toolbar input,.toolbar select,.toolbar button{font-size:12px;padding:3px 6px;border:1px solid #afb8c1;border-radius:3px;background:#fff}"
    ".toolbar button{cursor:pointer}.toolbar button:hover{background:#eaeef2}"
    ".copybtn{font-size:10px;padding:1px 4px;border:1px solid #d0d7de;background:#f6f8fa;border-radius:2px;cursor:pointer}"
    ".copybtn:hover{background:#eaeef2}"
    ".badge{display:inline-block;padding:0 4px;font-size:10px;border-radius:2px;border:1px solid #d0d7de;background:#f6f8fa;margin-left:3px}"
    ".badge-c32{background:#ffebe9;border-color:#cf222e;color:#cf222e;font-weight:bold}"
    ".badge-ok{background:#dafbe1;border-color:#2da44e;color:#1a7f37;font-weight:bold}"
    ".nav{display:flex;flex-wrap:wrap;gap:10px;margin:6px 0;font-size:12px}"
    ".hidden{display:none!important}"
)

JS = r"""
function applyFilters() {
  const q = (document.getElementById('f-q').value || '').toLowerCase().trim();
  const st = document.getElementById('f-state').value;
  const ms = document.getElementById('f-match').value;
  const sub = document.getElementById('f-sub').value;
  const ph = document.getElementById('f-phase').value;
  const tier = document.getElementById('f-tier').value;
  const rows = document.querySelectorAll('tr.fi');
  let shown = 0;
  rows.forEach(tr => {
    let ok = true;
    if (st && (tr.dataset.state || '') !== st) ok = false;
    if (ok && ms && (tr.dataset.match || '') !== ms) ok = false;
    if (ok && sub && (tr.dataset.sub || '') !== sub) ok = false;
    if (ok && ph && (tr.dataset.phase || '') !== ph) ok = false;
    if (ok && tier && !(tr.dataset.tier || '').startsWith(tier)) ok = false;
    if (ok && q && !tr.textContent.toLowerCase().includes(q)) ok = false;
    tr.classList.toggle('hidden', !ok);
    if (ok) shown++;
  });
  document.getElementById('f-count').textContent = shown + ' / ' + rows.length + ' rows shown';
  // Hide empty details only when a filter is active
  const filtering = !!(q || st || ms || sub || ph || tier);
  document.querySelectorAll('details.grp').forEach(d => {
    const vis = d.querySelectorAll('tr.fi:not(.hidden)').length;
    if (filtering) {
      d.classList.toggle('hidden', vis === 0);
      if (vis > 0 && (q || sub || ms || ph || tier || st)) d.open = true;
    } else {
      d.classList.remove('hidden');
    }
  });
}
function resetFilters() {
  ['f-q','f-state','f-match','f-sub','f-phase','f-tier'].forEach(id => { document.getElementById(id).value = ''; });
  applyFilters();
}
function setAllDetails(open) {
  document.querySelectorAll('details').forEach(d => { if (!d.classList.contains('hidden')) d.open = open; });
}
function jumpFilter(kind, val) {
  resetFilters();
  if (kind === 'sub') document.getElementById('f-sub').value = val;
  if (kind === 'state') document.getElementById('f-state').value = val;
  if (kind === 'match') document.getElementById('f-match').value = val;
  if (kind === 'phase') document.getElementById('f-phase').value = val;
  applyFilters();
  const target = kind === 'match' ? '#sec-ioctls' : '#sec-ioctls';
  document.querySelector(target)?.scrollIntoView({behavior:'smooth', block:'start'});
  return false;
}
function copyState(id, st) {
  const txt = JSON.stringify(id) + ': {"state": ' + JSON.stringify(st) + ', "note": ""}';
  navigator.clipboard?.writeText(txt).catch(() => {});
  const el = document.getElementById('f-count');
  const prev = el.textContent;
  el.textContent = 'Copied: ' + txt;
  setTimeout(() => { el.textContent = prev; }, 2200);
}
window.addEventListener('DOMContentLoaded', applyFilters);
"""


def page(title, body):
    return (
        '<!DOCTYPE html>\n<html lang="en"><head><meta charset="utf-8">'
        '<meta name="viewport" content="width=device-width, initial-scale=1">\n'
        f"<title>{esc(title)}</title>\n<style>{CSS}</style>\n</head><body>\n{body}"
        f"<script>{JS}</script>\n</body></html>\n"
    )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kernel", default=os.path.join(HERE, "..", ".."))
    ap.add_argument("--no-history", action="store_true")
    a = ap.parse_args()

    audit = os.path.join(HERE, "audit")
    audit_v3 = os.path.join(HERE, "audit_v3")
    if not os.path.isdir(audit):
        sys.exit("tracker/audit symlink missing (ref/dump-a22/kabi_audit_out)")

    state = json.load(open(os.path.join(HERE, "tracker_state.json"), encoding="utf-8"))
    cfg = load_kernel_cfg(a.kernel)
    live = load_live_abi(os.path.join(HERE, "live_abi.txt"))
    ws_mods = scan_workspace_modules()
    wmk_patches = sorted((k, v) for k, v in cfg.items() if k.startswith("CONFIG_WMK_PATCH_"))
    items, extras = collect(audit, audit_v3)
    resolve(items, state, cfg, live)
    lst = list(items.values())

    with open(os.path.join(HERE, "audit_nodes.txt"), "w", encoding="utf-8") as f:
        for it in sorted(lst, key=lambda i: i["id"]):
            if it["kind"] == "node":
                f.write(it["id"][5:] + "\n")

    total = collections.Counter(it["state"] for it in lst)
    now = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    by_sub = tally(lst, lambda i: i["subsystem"])
    by_phase = tally(lst, lambda i: i["phase"])
    by_kind = tally(lst, lambda i: i["kind"])
    ioctls = [i for i in lst if i["kind"] == "ioctl"]
    by_match = tally(ioctls, lambda i: i.get("match_status", "UNKNOWN_PROPRIETARY"))
    by_magic = tally(ioctls, lambda i: f"{i['magic_disp']} ({i.get('match_status', 'UNKNOWN_PROPRIETARY')})")
    dyn = extras["dynamic_ioctls"]
    n_verified = sum(1 for i in ioctls if i["verified"])

    json.dump({
        "generated": now,
        "percent": round(pct(total), 2),
        "total": dict(total),
        "ioctls_verified": n_verified,
        "ioctls_total_unique": len(ioctls),
        "dynamic_ioctl_sites": len(dyn),
        "live_abi_entries": len(live),
        "workspace_modules": ws_mods,
        "wmk_patches": dict(wmk_patches),
        "by_subsystem": {k: dict(v) for k, v in by_sub.items()},
        "by_phase": {str(k): dict(v) for k, v in by_phase.items()},
        "by_kind": {k: dict(v) for k, v in by_kind.items()},
        "by_match_status": {k: dict(v) for k, v in by_match.items()},
        "v3_summary": extras.get("v3_summary"),
    }, open(os.path.join(HERE, "progress.json"), "w", encoding="utf-8"), indent=1)

    json.dump({"generated": now, "items": lst, "dynamic_ioctls": dyn},
              open(os.path.join(HERE, "full_audit.json"), "w", encoding="utf-8"), indent=0)
    open(os.path.join(HERE, "progress.svg"), "w", encoding="utf-8").write(svg_bar(total))

    hist_path = os.path.join(HERE, "history.json")
    hist = json.load(open(hist_path, encoding="utf-8")) if os.path.exists(hist_path) else []
    if not a.no_history:
        day = now[:10]
        pt = {"date": day, "percent": round(pct(total), 2), "done": sum(total[s] for s in DONE),
              "stubbed": total["STUBBED"], "missing": total["MISSING"], "total": sum(total.values())}
        if hist and hist[-1]["date"] == day:
            hist[-1] = pt
        else:
            hist.append(pt)
        json.dump(hist, open(hist_path, "w", encoding="utf-8"), indent=1)

    dev = extras["device"]
    totals_raw = extras["totals"]
    built_shims = sum(1 for m in ws_mods if m["status"] == "BUILT")
    wmk_on = sum(1 for _, v in wmk_patches if v in ("y", "m"))

    b = [
        "<h1>SM-A225F Mainline ABI Tracker</h1>\n",
        '<img src="progress.svg" alt="progress">\n',
        '<div class="nav">'
        '<a href="#sec-ws">Workspace &amp; Patches</a> | '
        '<a href="#sec-phases">Phases</a> | '
        '<a href="#sec-subsys">Subsystems</a> | '
        '<a href="#sec-blockers">Boot Blockers</a> | '
        '<a href="#sec-ko">.ko Modules</a> | '
        '<a href="#sec-ioctls">Ioctls</a> | '
        '<a href="#sec-dyn">Dynamic</a> | '
        '<a href="#sec-nodes">All Paths</a> | '
        '<a href="#sec-supp">HALs / Services / Writes</a> | '
        '<a href="progress.json">progress.json</a> | '
        '<a href="full_audit.json">full_audit.json</a> | '
        '<a href="history.html">history.html</a>'
        '</div>\n',
        '<div class="kv">',
        f'<span><b>Model:</b> {esc(dev.get("ro.product.vendor.model") or "SM-A225F")}</span>',
        f'<span><b>SoC:</b> {esc(dev.get("ro.board.platform") or "mt6768")}</span>',
        f'<span><b>VNDK:</b> {esc(dev.get("ro.vndk.version") or "31")}</span>',
        f'<span><b>ELFs:</b> {esc(totals_raw.get("elves_audited", "?"))}</span>',
        f'<span><b>Static ioctls:</b> {len(ioctls)} ({n_verified} matched)</span>',
        f'<span><b>Dynamic sites:</b> {len(dyn)}</span>',
        f'<span><b>Real paths:</b> {len(extras["all_real_paths"])}</span>',
        f'<span><b>Regex noise:</b> {len(extras["regex_paths"])}</span>',
        f'<span><b>Built OOT .ko:</b> {built_shims}/{len(ws_mods)}</span>',
        f'<span><b>WMK patches on:</b> {wmk_on}/{len(wmk_patches)}</span>',
        f'<span><b>Live ABI probe:</b> {len(live)} nodes</span>',
        f'<span>{svg_history(hist, 300, 36)}</span>',
        "</div>\n",
    ]

    if extras.get("v3_summary"):
        vs = extras["v3_summary"]
        b.append(
            f'<div class="banner"><b>Verified header reconciliation active (<code>audit_v3</code>):</b> '
            f'<code>linux-mt6768</code> = <b>{vs["mainline_macros_indexed"]}</b> _IO* + '
            f'<b>{vs.get("mainline_legacy_indexed", 0)}</b> legacy hex; '
            f'<code>stock-4.14</code> (+connectivity) = <b>{vs["stock_macros_indexed"]}</b> _IO* + '
            f'<b>{vs.get("stock_legacy_indexed", 0)}</b> legacy hex; '
            f'reconciled <b>{vs["ioctls_total_sites"]}</b> call sites. '
            f'Ambiguous/unmatched ioctls are strictly labeled <code>AMBIGUOUS_COLLISION</code> or '
            f'<code>UNKNOWN_PROPRIETARY</code> — never guessed from 1-byte magics.</div>\n'
        )

    # Global sticky interactive filter toolbar
    sub_opts = "".join(f'<option value="{esc(s)}">{esc(s)}</option>' for s in sorted(by_sub))
    ms_opts = "".join(f'<option value="{esc(m)}">{esc(m)}</option>' for m in MATCH_ORDER)
    ph_opts = "".join(f'<option value="{n}">Phase {n}: {esc(nm)}</option>' for n, nm, _ in PHASES)
    b.append(
        '<div class="toolbar">'
        '<input id="f-q" type="search" placeholder="Search hex, macro, /dev, binary, symbol, HAL..." style="min-width:260px" oninput="applyFilters()">'
        '<select id="f-state" onchange="applyFilters()"><option value="">State: All</option>'
        + "".join(f'<option value="{s}">{s}</option>' for s in STATES)
        + '</select>'
        '<select id="f-match" onchange="applyFilters()"><option value="">Match: All</option>' + ms_opts + '</select>'
        '<select id="f-sub" onchange="applyFilters()"><option value="">Subsystem: All</option>' + sub_opts + '</select>'
        '<select id="f-phase" onchange="applyFilters()"><option value="">Phase: All</option>' + ph_opts + '</select>'
        '<select id="f-tier" onchange="applyFilters()"><option value="">Tier: All</option>'
        '<option value="tier0">tier0</option><option value="tier1">tier1</option>'
        '<option value="tier2">tier2</option><option value="tier3">tier3</option></select>'
        '<button onclick="resetFilters()">Reset</button>'
        '<button onclick="setAllDetails(true)">Expand all</button>'
        '<button onclick="setAllDetails(false)">Collapse all</button>'
        '<span id="f-count" class="muted"></span>'
        '</div>\n'
    )

    # Workspace & WMK patches live status
    b.append('<h2 id="sec-ws">Workspace Modules &amp; Mainline Patch Gates</h2>\n<div class="cols"><div>\n')
    b.append("<h3>a22/shims &amp; a22/ext-modules</h3>\n<table>"
             "<tr><th class='l'>Dir</th><th class='l'>Kbuild</th><th class='l'>Sources</th>"
             "<th class='l'>Built .ko</th><th class='l'>Status</th></tr>\n")
    for m in ws_mods:
        cls = "badge-ok" if m["status"] == "BUILT" else ""
        b.append(row([
            f"<td class='l'><code>{esc(m['group'])}/{esc(m['name'])}</code></td>",
            f"<td class='l'>{esc(m['kbuild'])}</td>",
            f"<td class='l muted'>{esc(', '.join(m['c_files']) or '-')}</td>",
            f"<td class='l'><code>{esc(', '.join(m['ko_info']) or '-')}</code></td>",
            f"<td class='l'><span class='badge {cls}'>{esc(m['status'])}</span></td>",
        ]))
    b.append("</table>\n</div><div>\n")
    b.append(f"<h3>CONFIG_WMK_PATCH_* in linux-mt6768/.config ({wmk_on}/{len(wmk_patches)} on)</h3>\n")
    b.append("<details open><summary>Show all patch toggles</summary><table><tr><th class='l'>Option</th><th class='l'>Value</th></tr>\n")
    for k, v in wmk_patches:
        c = "#1a7f37" if v in ("y", "m") else "#57606a"
        b.append(row([f"<td class='l'><code>{esc(k)}</code></td>", f"<td class='l' style='color:{c};font-weight:bold'>{esc(v)}</td>"]))
    b.append("</table></details>\n</div></div>\n")

    # Phases
    b.append('<h2 id="sec-phases">Phases (Boot-Chain Order)</h2>\n<table>\n'
             "<tr><th class='l'>Phase</th><th>Bar</th><th>Done</th><th>Stubbed</th>"
             "<th>Missing</th><th>Ignored</th><th>Total</th><th>%</th><th class='l'>Exit gate</th></tr>\n")
    for n, name, gate in PHASES:
        c = by_phase.get(n, collections.Counter())
        b.append(row([
            f"<td class='l'><a href='#' onclick=\"return jumpFilter('phase','{n}')\">{n}. {esc(name)}</a></td>",
            f"<td>{mini_bar(c)}</td>",
            f"<td>{sum(c[s] for s in DONE)}</td>",
            f"<td>{c['STUBBED']}</td>",
            f"<td>{c['MISSING']}</td>",
            f"<td>{c['IGNORED']}</td>",
            f"<td>{sum(c.values())}</td>",
            f"<td>{round(pct(c))}%</td>",
            f"<td class='l'>{esc(gate)}</td>",
        ]))
    b.append("</table>\n")

    # Subsystems + Item kinds + Match status
    b.append('<h2 id="sec-subsys">Subsystems &amp; Breakdown</h2>\n')
    b.append(table_by("Subsystem", by_sub, click_attr="sub"))
    b.append('<div class="cols"><div>\n<h3>Item kinds</h3>\n' + table_by("Kind", by_kind) + '</div><div>\n')
    b.append("<h3>Ioctl match_status (verified header reconciliation)</h3>\n"
             + table_by("match_status", by_match, order=[k for k in MATCH_ORDER if k in by_match], click_attr="match")
             + "</div></div>\n")

    # Still needed
    b.append('<h2>Still Needed</h2>\n<div class="cols"><div>\n')
    b.append("<h3>Outstanding items by subsystem</h3>\n" + bars(by_sub, 20))
    b.append("<h3>Outstanding static ioctls by raw magic</h3>\n" + bars(by_magic, 25))
    b.append("</div><div>\n")
    b.append("<h3>Open landmines</h3>\n<table><tr><th class='l'>ID</th><th class='l'>Sev</th><th class='l'>State</th><th class='l'>Note</th></tr>\n")
    for it in sorted((i for i in lst if i["kind"] == "landmine"), key=lambda i: (i["state"] == "NATIVE", i["label"])):
        b.append(row([
            f"<td class='l'><code>{esc(it['label'])}</code></td>",
            f"<td class='l'>{esc(it.get('severity', ''))}</td>",
            state_cell(it["state"]),
            f"<td class='l'>{esc(it['note'])}</td>",
        ]))
    b.append("</table>\n<h3>Out-of-tree .ko summary</h3>\n<table><tr><th class='l'>Module</th><th>In 7.4</th><th>Miss 7.4</th><th class='l'>State</th></tr>\n")
    for it in sorted((i for i in lst if i["kind"] == "ko"), key=lambda i: i["label"]):
        b.append(row([
            f"<td class='l'><code>{esc(it['label'])}</code></td>",
            f"<td>{esc(it.get('present_in_74', '-'))}</td>",
            f"<td>{esc(it.get('missing_in_74', '-'))}</td>",
            state_cell(it["state"]),
        ]))
    b.append("</table>\n</div></div>\n")

    # Boot-critical blockers ranking
    be = extras.get("boot_elves") or []
    b.append(f'<h2 id="sec-blockers">Boot-Critical Binary Blocker Ranking ({len(be)})</h2>\n')
    b.append("<details open><summary>Top tier0/tier1/tier2 ELFs by actionable ioctl sites</summary>\n"
             "<table><tr><th class='l'>Binary</th><th class='l'>Tier</th><th class='l'>Subsystem</th>"
             "<th>Actionable</th><th>Stock</th><th>Mismatch</th><th>Ambig</th><th>Unknown</th><th>Dyn</th><th>Native</th><th class='l'>/dev hints</th></tr>\n")
    for e in be:
        b.append(row([
            f"<td class='l'><code>{esc(e['binary'])}</code></td>",
            f"<td class='l'>{esc(e['boot_tier'])}</td>",
            f"<td class='l'>{esc(e['subsystem'])}</td>",
            f"<td><b>{e['actionable_sites']}</b></td>",
            f"<td>{e['stock_exact']}</td>",
            f"<td>{e['abi_mismatch']}</td>",
            f"<td>{e['ambiguous']}</td>",
            f"<td>{e['unknown']}</td>",
            f"<td>{e['dynamic']}</td>",
            f"<td>{e['native']}</td>",
            f"<td class='l muted'><code>{esc(', '.join(e.get('dev_hints') or []))}</code></td>",
        ], f' class="fi" data-sub="{esc(e["subsystem"])}" data-tier="{esc(e["boot_tier"])}" data-phase="{SUBSYS_PHASE.get(e["subsystem"], 1)}"'))
    b.append("</table></details>\n")

    # Landmines full
    lms = sorted((i for i in lst if i["kind"] == "landmine"), key=lambda i: i["label"])
    b.append(f"<details><summary>Landmines full detail ({len(lms)})</summary>\n<table>"
             "<tr><th class='l'>ID</th><th class='l'>Sev</th><th class='l'>Status</th><th class='l'>State</th>"
             "<th class='l'>Summary</th><th class='l'>Mitigation</th></tr>\n")
    for it in lms:
        b.append(row([
            f"<td class='l'><code>{esc(it['label'])}</code></td>",
            f"<td class='l'>{esc(it.get('severity', ''))}</td>",
            f"<td class='l'>{esc(it.get('status', ''))}</td>",
            state_cell(it["state"]),
            f"<td class='l'>{esc(it.get('summary', ''))}</td>",
            f"<td class='l'>{esc(it.get('mitigation', ''))}</td>",
        ], f' class="fi" data-state="{esc(it["state"])}" data-sub="{esc(it["subsystem"])}" data-phase="{it["phase"]}"'))
    b.append("</table></details>\n")

    # .ko full missing symbols
    kos = sorted((i for i in lst if i["kind"] == "ko"), key=lambda i: i["label"])
    b.append(f'<h2 id="sec-ko">Out-of-Tree .ko Modules — Full Symbol Diff ({len(kos)})</h2>\n')
    for it in kos:
        ms = it.get("missing_syms") or []
        b.append(
            f"<details class='grp'><summary><code>{esc(it.get('ko_path', it['label']))}</code> "
            f"[{esc(it['state'])}] — undef={esc(it.get('undefined_syms', '?'))}, "
            f"in_7.4={esc(it.get('present_in_74', '-'))}, missing_7.4={esc(it.get('missing_in_74', '-'))}</summary>\n"
            f"<p class='muted'><b>Tier:</b> {esc(it.get('boot_tier', ''))} | "
            f"<b>Subsystem:</b> {esc(it['subsystem'])} | "
            f"<b>Vermagic:</b> <code>{esc(it.get('vermagic', ''))}</code> | "
            f"<b>Note:</b> {esc(it['note'])}</p>\n"
            f"<p><b>Missing symbols ({len(ms)}):</b> <code>{esc(', '.join(ms) or 'none')}</code></p></details>\n"
        )

    # Kconfig fragment
    kcs = sorted((i for i in lst if i["kind"] == "kconfig"), key=lambda i: (i["state"] == "NATIVE", i["label"]))
    b.append(f"<details><summary>Kconfig fragment vs live .config ({len(kcs)})</summary>\n<table>"
             "<tr><th class='l'>Symbol</th><th class='l'>Expected</th><th class='l'>Live .config</th>"
             "<th class='l'>State</th><th class='l'>Reason</th></tr>\n")
    for it in kcs:
        b.append(row([
            f"<td class='l'><code>{esc(it['label'])}</code></td>",
            f"<td class='l'><code>{esc(it.get('expected', ''))}</code></td>",
            f"<td class='l'><code>{esc(it.get('live_cfg', ''))}</code></td>",
            state_cell(it["state"]),
            f"<td class='l'>{esc(it.get('reason', ''))}</td>",
        ], f' class="fi" data-state="{esc(it["state"])}" data-sub="{esc(it["subsystem"])}" data-phase="{it["phase"]}"'))
    b.append("</table></details>\n")

    # ALL static ioctls grouped by subsystem
    b.append(f'<h2 id="sec-ioctls">All Static Ioctls ({len(ioctls)})</h2>\n')
    ioctls_by_sub = collections.defaultdict(list)
    for it in ioctls:
        ioctls_by_sub[it["subsystem"]].append(it)
    for sub in sorted(ioctls_by_sub):
        sub_list = sorted(ioctls_by_sub[sub], key=lambda i: (MATCH_ORDER.index(i["match_status"]) if i.get("match_status") in MATCH_ORDER else 99, i["magic_disp"], i["cmd_hex"]))
        sc = collections.Counter(i["state"] for i in sub_list)
        b.append(
            f"<details class='grp'><summary>{esc(sub)} — {len(sub_list)} unique ioctls "
            f"(done={sum(sc[s] for s in DONE)}, stub={sc['STUBBED']}, miss={sc['MISSING']})</summary>\n"
            "<table><tr><th class='l'>cmd_hex</th><th class='l'>Magic</th><th class='l'>Dir</th><th>Nr</th>"
            "<th>Size</th><th>Sites</th><th class='l'>Match / Struct / Candidates</th>"
            "<th class='l'>State</th><th class='l'>All Binaries</th><th class='l'>Note</th><th>Act</th></tr>\n"
        )
        for it in sub_list:
            ms = it.get("match_status", "UNKNOWN_PROPRIETARY")
            mc = MATCH_COLORS.get(ms, "#57606a")
            c32 = "<span class='badge badge-c32'>COMPAT32</span>" if it.get("compat32_diff") else ""
            if ms in ("MAINLINE_NATIVE", "MAINLINE_ABI_MISMATCH", "STOCK_EXACT_MATCH"):
                lbl = f"<b style='color:{mc}'>{esc(ms)}</b> <code>{esc(it['kernel_match'])}</code>{c32}"
                if it.get("struct_arg"):
                    lbl += f"<br><span class='muted'>arg: <code>{esc(it['struct_arg'])}</code></span>"
            elif ms == "AMBIGUOUS_COLLISION":
                cs = "; ".join(f"{c['macro']} [{c['tree']} {c['file']}]" for c in (it.get("candidates") or [])[:5])
                if len(it.get("candidates") or []) > 5:
                    cs += f" (+{len(it['candidates']) - 5})"
                lbl = f"<b style='color:{mc}'>AMBIGUOUS_COLLISION</b><br><span class='muted'>{esc(cs)}</span>"
            else:
                lbl = f"<b style='color:{mc}'>UNKNOWN_PROPRIETARY</b> <span class='muted'>(old hint: {esc(it['heuristic_label'])})</span>"
            if it.get("fd_path_hint"):
                lbl += f" <span class='badge'>fd:{esc(it['fd_path_hint'])}</span>"
            bins = ", ".join(os.path.basename(x) for x in it["binaries"])
            sz = f"{it['size']}" + (f"/{it['size32']}" if it.get("size32") is not None and it["size32"] != it["size"] else "")
            b.append(row([
                f"<td class='l'><code>{esc(it['cmd_hex'])}</code></td>",
                f"<td class='l'><code>{esc(it['magic_disp'])}</code></td>",
                f"<td class='l'>{esc(it['dir'])}</td>",
                f"<td>{esc(it['nr'])}</td>",
                f"<td>{esc(sz)}</td>",
                f"<td>{it['call_sites']}</td>",
                f"<td class='l'>{lbl}</td>",
                state_cell(it["state"]),
                f"<td class='l muted'>{esc(bins)}</td>",
                f"<td class='l'>{esc(it['note'])}</td>",
                f"<td><button class='copybtn' onclick=\"copyState('{esc(it['id'])}','{esc(it['state'])}')\">JSON</button></td>",
            ], f' class="fi" data-state="{esc(it["state"])}" data-match="{esc(ms)}" data-sub="{esc(sub)}" data-phase="{it["phase"]}" data-tier="{esc(it.get("boot_tier",""))}"'))
        b.append("</table></details>\n")

    # Dynamic ioctls
    b.append(f'<h2 id="sec-dyn">Dynamic / Unresolved Ioctl Call Sites ({len(dyn)})</h2>\n')
    dyn_by_sub = collections.defaultdict(list)
    for d in dyn:
        dyn_by_sub[d["subsystem"]].append(d)
    for sub in sorted(dyn_by_sub):
        dl = sorted(dyn_by_sub[sub], key=lambda d: (d["binary"], d["func"], d["addr"]))
        b.append(f"<details class='grp'><summary>{esc(sub)} — {len(dl)} dynamic sites</summary>\n"
                 "<table><tr><th class='l'>Binary</th><th class='l'>Tier</th><th class='l'>Function</th>"
                 "<th class='l'>Addr</th><th class='l'>Via</th><th class='l'>Disasm</th></tr>\n")
        for d in dl:
            b.append(row([
                f"<td class='l'><code>{esc(d['binary'])}</code></td>",
                f"<td class='l'>{esc(d['boot_tier'])}</td>",
                f"<td class='l'><code>{esc(d['func'])}</code></td>",
                f"<td class='l'><code>{esc(d['addr'])}</code></td>",
                f"<td class='l'><code>{esc(d['via'])}</code></td>",
                f"<td class='l'>{'yes' if d['has_disasm'] else 'no'}</td>",
            ], f' class="fi" data-match="UNRESOLVED_DYNAMIC" data-sub="{esc(sub)}" data-phase="{SUBSYS_PHASE.get(sub, 1)}" data-tier="{esc(d["boot_tier"])}"'))
        b.append("</table></details>\n")

    # ALL concrete paths (primary tracked nodes + extra /sys /proc /d /config /mnt/vendor /efs)
    nodes_map = {i["label"]: i for i in lst if i["kind"] == "node"}
    real_paths = extras["all_real_paths"]
    b.append(f'<h2 id="sec-nodes">All Concrete Kernel / Device Paths ({len(real_paths)})</h2>\n')
    buckets = collections.defaultdict(list)
    for r in real_paths:
        p = r.get("path", "")
        if p.startswith("/dev/"):
            k = "/dev/*"
        elif p.startswith("/sys/"):
            k = "/sys/*"
        elif p.startswith("/proc/"):
            k = "/proc/*"
        else:
            k = "/d, /config, /mnt/vendor, /efs"
        buckets[k].append(r)
    for bk in ("/dev/*", "/sys/*", "/proc/*", "/d, /config, /mnt/vendor, /efs"):
        bl = sorted(buckets.get(bk, []), key=lambda x: x.get("path", ""))
        b.append(f"<details class='grp'><summary>{esc(bk)} — {len(bl)} concrete paths</summary>\n"
                 "<table><tr><th class='l'>Path</th><th class='l'>Subsystem</th><th class='l'>State</th>"
                 "<th class='l'>Live</th><th class='l'>Sources</th><th class='l'>Note</th></tr>\n")
        for r in bl:
            p = r.get("path", "")
            sub = r.get("subsystem") or "other"
            ni = nodes_map.get(p)
            st = ni["state"] if ni else "TRACKED_INFO"
            lv = ni.get("live_status", "-") if ni else live.get(p, "-")
            nt = ni["note"] if ni else ""
            srcs = ", ".join((r.get("sources") or [])[:4])
            if len(r.get("sources") or []) > 4:
                srcs += f" (+{len(r['sources']) - 4})"
            sc_td = state_cell(st) if ni else '<td class="l muted">INFO</td>'
            b.append(row([
                f"<td class='l'><code>{esc(p)}</code></td>",
                f"<td class='l'>{esc(sub)}</td>",
                sc_td,
                f"<td class='l'>{esc(lv)}</td>",
                f"<td class='l muted'>{esc(srcs)}</td>",
                f"<td class='l'>{esc(nt)}</td>",
            ], f' class="fi" data-state="{esc(st if ni else "")}" data-sub="{esc(sub)}" data-phase="{SUBSYS_PHASE.get(sub, 1)}"'))
        b.append("</table></details>\n")

    # Supplementary tables
    b.append('<h2 id="sec-supp">Supplementary Audit Tables</h2>\n')
    ab = extras["androidboot_args"]
    b.append(f"<details class='grp'><summary>androidboot.* cmdline args ({len(ab)})</summary>\n"
             "<table><tr><th class='l'>Arg</th><th>Refs</th><th class='l'>Sample sources</th></tr>\n")
    for r in ab:
        b.append(row([
            f"<td class='l'><code>{esc(r.get('cmdline_key', ''))}</code></td>",
            f"<td>{esc(r.get('referenced_by_count', ''))}</td>",
            f"<td class='l muted'>{esc(r.get('sample_sources', ''))}</td>",
        ], ' class="fi"'))
    b.append("</table></details>\n")

    vh = extras["vintf_hals"]
    b.append(f"<details class='grp'><summary>VINTF HALs ({len(vh)})</summary>\n"
             "<table><tr><th class='l'>Subsystem</th><th class='l'>Format</th><th class='l'>Transport</th>"
             "<th class='l'>Name</th><th class='l'>Versions</th><th class='l'>FQNames</th><th class='l'>File</th></tr>\n")
    for r in vh:
        sub = r.get("subsystem", "")
        b.append(row([
            f"<td class='l'>{esc(sub)}</td>",
            f"<td class='l'>{esc(r.get('format', ''))}</td>",
            f"<td class='l'>{esc(r.get('transport', ''))}</td>",
            f"<td class='l'><code>{esc(r.get('name', ''))}</code></td>",
            f"<td class='l'>{esc(r.get('versions', ''))}</td>",
            f"<td class='l muted'>{esc(r.get('fqnames', ''))}</td>",
            f"<td class='l muted'>{esc(r.get('file', ''))}</td>",
        ], f' class="fi" data-sub="{esc(sub)}" data-phase="{SUBSYS_PHASE.get(sub, 1)}"'))
    b.append("</table></details>\n")

    svcs = extras["init_services"]
    b.append(f"<details class='grp'><summary>Init services ({len(svcs)})</summary>\n"
             "<table><tr><th class='l'>Service</th><th class='l'>Subsystem</th><th class='l'>Binary</th>"
             "<th class='l'>Class</th><th class='l'>User/Group</th><th class='l'>RC file</th></tr>\n")
    for s in sorted(svcs, key=lambda x: (x.get("subsystem", ""), x.get("name", ""))):
        sub = s.get("subsystem", "")
        b.append(row([
            f"<td class='l'><code>{esc(s.get('name', ''))}</code></td>",
            f"<td class='l'>{esc(sub)}</td>",
            f"<td class='l'><code>{esc(s.get('binary') or s.get('exe') or '')}</code></td>",
            f"<td class='l'>{esc(s.get('class', ''))}</td>",
            f"<td class='l'>{esc(s.get('user', ''))}:{esc(s.get('group', ''))}</td>",
            f"<td class='l muted'>{esc(s.get('rc_file', ''))}</td>",
        ], f' class="fi" data-sub="{esc(sub)}" data-phase="{SUBSYS_PHASE.get(sub, 1)}"'))
    b.append("</table></details>\n")

    writes = extras["init_sysfs_writes"]
    b.append(f"<details class='grp'><summary>Init sysfs/proc writes ({len(writes)})</summary>\n"
             "<table><tr><th class='l'>Trigger</th><th class='l'>Path</th><th class='l'>Value</th><th class='l'>RC file</th></tr>\n")
    for r in writes:
        b.append(row([
            f"<td class='l'>{esc(r.get('trigger', ''))}</td>",
            f"<td class='l'><code>{esc(r.get('path', ''))}</code></td>",
            f"<td class='l'><code>{esc(r.get('value', ''))}</code></td>",
            f"<td class='l muted'>{esc(r.get('rc_file', ''))}</td>",
        ], ' class="fi"'))
    b.append("</table></details>\n")

    rpaths = extras.get("regex_paths") or []
    if rpaths:
        b.append(f"<details class='grp'><summary>Filtered regex/printf path patterns ({len(rpaths)})</summary>\n"
                 "<table><tr><th class='l'>Pattern</th><th class='l'>Subsystem</th><th class='l'>Sources</th></tr>\n")
        for r in sorted(rpaths, key=lambda x: x.get("path", "")):
            sub = r.get("subsystem", "")
            b.append(row([
                f"<td class='l'><code>{esc(r.get('path', ''))}</code></td>",
                f"<td class='l'>{esc(sub)}</td>",
                f"<td class='l muted'>{esc(', '.join((r.get('sources') or [])[:3]))}</td>",
            ], f' class="fi" data-sub="{esc(sub)}"'))
        b.append("</table></details>\n")

    b.append(f'<p class="muted">Generated <time>{now}</time>. <a href="history.html">Progress history</a> (one point per day). Never hand-edit this file; edit <code>tracker_state.json</code> and re-run <code>abi_tracker.py</code>.</p>\n')
    open(os.path.join(HERE, "PROGRESS.html"), "w", encoding="utf-8").write(page("a22 mainline ABI tracker", "".join(b)))

    hb = [
        "<h1>Progress history</h1>\n",
        svg_history(hist, 900, 140),
        "<table>\n<tr><th class='l'>Date</th><th>Done</th><th>Stubbed</th><th>Missing</th><th>Total</th><th>%</th></tr>\n",
    ]
    for p in reversed(hist):
        hb.append(row([
            f"<td class='l'>{esc(p['date'])}</td>",
            f"<td>{p.get('done', 0)}</td>",
            f"<td>{p.get('stubbed', 0)}</td>",
            f"<td>{p.get('missing', 0)}</td>",
            f"<td>{p.get('total', 0)}</td>",
            f"<td>{p.get('percent', 0):.2f}%</td>",
        ]))
    hb.append('</table>\n<p><a href="PROGRESS.html">Back</a></p>\n')
    open(os.path.join(HERE, "history.html"), "w", encoding="utf-8").write(page("a22 mainline ABI history", "".join(hb)))

    print(
        f"items={len(lst)} done={sum(total[s] for s in DONE)} stubbed={total['STUBBED']} "
        f"missing={total['MISSING']} ignored={total['IGNORED']} dyn={len(dyn)} "
        f"matched_ioctls={n_verified}/{len(ioctls)} {pct(total):.2f}% -> tracker/PROGRESS.html"
    )


if __name__ == "__main__":
    main()
