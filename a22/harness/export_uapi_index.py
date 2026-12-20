#!/usr/bin/env python3
"""Export verified _IO/_IOR/_IOW/_IOWR, wrapper-macro, varlen, and legacy hex
ioctl definitions from a Linux kernel source tree (plus optional extra dirs).

Zero guessing: only emits macros whose numeric command/type/nr evaluate cleanly
from the actual source text. Unresolved expressions are counted separately.
"""
import argparse
import collections
import json
import os
import re
import sys

SKIP_DIRS_DEFAULT = {
    ".git",
    "a22",
    "Documentation",
    "tools",
    "samples",
    "scripts",
    "LICENSES",
    "rust",
}

OTHER_MTK_SOCS = {
    "mt6735", "mt6739", "mt6755", "mt6757", "mt6758", "mt6761", "mt6763",
    "mt6765", "mt6771", "mt6779", "mt6781", "mt6785", "mt6795", "mt6797",
    "mt6799", "mt6833", "mt6853", "mt6873", "mt6877", "mt6885", "mt6893",
    "mt6983", "mt8163", "mt8167", "mt8168", "mt8173", "mt8183", "mt8186",
    "mt8188", "mt8192", "mt8195",
}

DIR_MAP = {"_IO": 0, "_IOW": 1, "_IOR": 2, "_IOWR": 3, "_IOC": -1}

# Built-in well-known kernel wrapper macros (all verified in Linux uapi / MTK video headers)
BUILTIN_WRAPPERS = {
    "DRM_IO":   (0, 0x64, 0),
    "DRM_IOR":  (2, 0x64, 0),
    "DRM_IOW":  (1, 0x64, 0),
    "DRM_IOWR": (3, 0x64, 0),
    "MTK_IO":   (0, 0x4f, 0),
    "MTK_IOR":  (2, 0x4f, 0),
    "MTK_IOW":  (1, 0x4f, 0),
    "MTK_IOWR": (3, 0x4f, 0),
    "DISP_IO":  (0, 0x4f, 0),
    "DISP_IOR": (2, 0x4f, 0),
    "DISP_IOW": (1, 0x4f, 0),
    "DISP_IOWR": (3, 0x4f, 0),
    "V4L2_IO":  (0, ord("V"), 0),
}

LEGACY_UAPI_FILES = (
    "sockios.h", "termios.h", "ioctls.h", "loop.h", "nbd.h", "fs.h",
    "fb.h", "kd.h", "wireless.h", "cdrom.h", "i2c-dev.h", "sg.h", "vt.h",
    "ppdev.h", "ppp-ioctl.h", "soundcard.h", "fd.h", "blkpg.h", "if_tun.h",
    "rfkill.h", "raid/md_u.h", "dm-ioctl.h",
)

RE_DEFINE_CONST = re.compile(
    r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)\s+([^\r\n]+?)\s*$"
)
RE_DEFINE_HEX_LEGACY = re.compile(
    r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)\s+(0x[0-9a-fA-F]{3,4})[uUlL]*\s*$"
)
RE_DEFINE_WRAP = re.compile(
    r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)(?:\s*,\s*([A-Za-z_][A-Za-z0-9_]*))?\s*\)\s*"
    r"(_IO|_IOR|_IOW|_IOWR)\s*\(\s*([^,\)]+?)\s*,\s*([^,\)]+?)(?:\s*,\s*[^,\)]+)?\s*\)"
)
RE_ENUM_CONST = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s*(?:=\s*([^,\r\n}]+))?\s*,")
RE_IOC_START = re.compile(
    r"(?:^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)(?:\s*\(([A-Za-z_][A-Za-z0-9_]*)\))?\s+|^\s*([A-Za-z_][A-Za-z0-9_]*)\s*=\s*)"
    r"\(*\s*([A-Za-z_][A-Za-z0-9_]*)\s*\(",
    re.M,
)

PRIMITIVE_SIZES_64 = {
    "char": 1, "signed char": 1, "unsigned char": 1,
    "__s8": 1, "__u8": 1, "s8": 1, "u8": 1, "int8_t": 1, "uint8_t": 1, "bool": 1,
    "short": 2, "unsigned short": 2, "signed short": 2, "short int": 2,
    "__s16": 2, "__u16": 2, "s16": 2, "u16": 2, "int16_t": 2, "uint16_t": 2,
    "int": 4, "unsigned": 4, "unsigned int": 4, "signed int": 4, "signed": 4,
    "__s32": 4, "__u32": 4, "s32": 4, "u32": 4, "int32_t": 4, "uint32_t": 4,
    "__le32": 4, "__be32": 4, "compat_int_t": 4, "compat_uint_t": 4,
    "compat_ulong_t": 4, "compat_long_t": 4, "compat_uptr_t": 4, "compat_size_t": 4,
    "long": 8, "unsigned long": 8, "signed long": 8, "long int": 8,
    "long long": 8, "unsigned long long": 8,
    "__s64": 8, "__u64": 8, "s64": 8, "u64": 8, "int64_t": 8, "uint64_t": 8,
    "size_t": 8, "ssize_t": 8, "loff_t": 8, "off_t": 8, "pid_t": 4,
    "__kernel_size_t": 8, "__kernel_ulong_t": 8, "__kernel_long_t": 8,
}
PRIMITIVE_SIZES_32 = dict(PRIMITIVE_SIZES_64, **{
    "long": 4, "unsigned long": 4, "signed long": 4, "long int": 4,
    "size_t": 4, "ssize_t": 4, "off_t": 4,
    "__kernel_size_t": 4, "__kernel_ulong_t": 4, "__kernel_long_t": 4,
})

RE_ARRAY_TYPE = re.compile(r"^(.+?)\s*\[\s*(0x[0-9a-fA-F]+|\d+)\s*\]$")
RE_CHAR_LITERAL = re.compile(r"^'(.|\\x[0-9a-fA-F]{2}|\\[nrt0'\"\\])'$")
RE_NUM = re.compile(r"^(0x[0-9a-fA-F]+|0[0-7]*|\d+)[uUlL]*$")
RE_CAST = re.compile(
    r"\(\s*(?:unsigned|signed|int|long|short|char|u8|u16|u32|u64|__u32|__u64|__u8|uint32_t|uint8_t|size_t)"
    r"(?:\s+(?:int|long|short|char))?\s*\)"
)


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return text


def join_continuations(text):
    return re.sub(r"\\\r?\n", " ", text)


def split_balanced_args(s, start_idx):
    depth = 0
    cur = []
    args = []
    i = start_idx
    n = len(s)
    while i < n:
        ch = s[i]
        if ch == "(":
            depth += 1
            if depth > 1:
                cur.append(ch)
        elif ch == ")":
            depth -= 1
            if depth == 0:
                a = "".join(cur).strip()
                if a:
                    args.append(a)
                return args, i
            cur.append(ch)
        elif ch == "," and depth == 1:
            args.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
        i += 1
    return None, start_idx


def eval_int_expr(expr, local_c, global_c, depth=0):
    if depth > 10 or not expr:
        return None
    e = RE_CAST.sub("", expr.strip()).strip()
    if "," in e or ";" in e:
        return None
    while e.startswith("(") and e.endswith(")"):
        d = 0
        ok = True
        for idx, ch in enumerate(e):
            if ch == "(":
                d += 1
            elif ch == ")":
                d -= 1
                if d == 0 and idx != len(e) - 1:
                    ok = False
                    break
        if ok and d == 0:
            e = e[1:-1].strip()
        else:
            break

    mc = RE_CHAR_LITERAL.match(e)
    if mc:
        lit = mc.group(1)
        if lit.startswith("\\x"):
            return int(lit[2:], 16)
        escapes = {"\\n": 10, "\\r": 13, "\\t": 9, "\\0": 0, "\\'": 39, '\\"': 34, "\\\\": 92}
        return escapes.get(lit, ord(lit) if len(lit) == 1 else None)

    mn = RE_NUM.match(e)
    if mn:
        try:
            tok = mn.group(1)
            if tok.startswith(("0x", "0X")):
                return int(tok, 16)
            if len(tok) > 1 and tok.startswith("0") and all(c in "01234567" for c in tok):
                return int(tok, 8)
            return int(tok, 10)
        except ValueError:
            return None

    if re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", e):
        if e in local_c:
            val = local_c[e]
            return val if isinstance(val, int) else eval_int_expr(val, local_c, global_c, depth + 1)
        if e in global_c:
            val = global_c[e]
            return val if isinstance(val, int) else eval_int_expr(val, local_c, global_c, depth + 1)
        return None

    if e.startswith("~"):
        v = eval_int_expr(e[1:], local_c, global_c, depth + 1)
        return (~v) & 0xFFFFFFFF if v is not None else None

    for ops in (("|",), ("^",), ("&",), ("<<", ">>"), ("+", "-")):
        d = 0
        i = len(e) - 1
        while i >= 0:
            ch = e[i]
            if ch == ")":
                d += 1
            elif ch == "(":
                d -= 1
            elif d == 0:
                for op in ops:
                    if i - len(op) + 1 >= 0 and e[i - len(op) + 1:i + 1] == op:
                        lhs = e[:i - len(op) + 1].strip()
                        rhs = e[i + 1:].strip()
                        if not lhs or not rhs:
                            continue
                        a = eval_int_expr(lhs, local_c, global_c, depth + 1)
                        b = eval_int_expr(rhs, local_c, global_c, depth + 1)
                        if a is None or b is None:
                            return None
                        if op == "|":
                            return a | b
                        if op == "^":
                            return a ^ b
                        if op == "&":
                            return a & b
                        if op == "<<":
                            return a << b
                        if op == ">>":
                            return a >> b
                        if op == "+":
                            return a + b
                        if op == "-":
                            return a - b
            i -= 1
    return None


def estimate_arg_size(type_str, sizes_map):
    if not type_str:
        return None, None
    t = " ".join(type_str.replace("const ", "").split()).strip()
    if t.endswith("*"):
        return (8 if sizes_map["long"] == 8 else 4), "pointer"
    if t in sizes_map:
        return sizes_map[t], "primitive"
    ma = RE_ARRAY_TYPE.match(t)
    if ma:
        base, cnt = ma.group(1).strip(), int(ma.group(2), 0)
        bs, _ = estimate_arg_size(base, sizes_map)
        if bs is not None:
            return bs * cnt, "array"
    return None, None


def should_skip_path(rel_path, target_soc, include_all_arch):
    parts = rel_path.split("/")
    if not include_all_arch and parts[0] == "arch" and len(parts) > 1 and parts[1] not in ("arm64", "arm"):
        return True
    if target_soc:
        low = rel_path.lower()
        for soc in OTHER_MTK_SOCS:
            if soc != target_soc and f"/{soc}/" in f"/{low}/":
                return True
    return False


def iter_source_files(src_root, target_soc, include_all_arch, prefix=""):
    for root, dirs, files in os.walk(src_root):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS_DEFAULT]
        for fn in files:
            if not fn.endswith((".h", ".c")):
                continue
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, src_root)
            if prefix:
                rel = f"{prefix}/{rel}"
            if should_skip_path(rel, target_soc, include_all_arch):
                continue
            yield full, rel


def collect_global_consts(files):
    candidates = collections.defaultdict(set)
    for full, rel in files:
        if not rel.endswith(".h"):
            continue
        try:
            raw = open(full, encoding="utf-8", errors="replace").read()
        except OSError:
            continue
        if "#define" not in raw:
            continue
        for line in strip_comments(raw).splitlines():
            m = RE_DEFINE_CONST.match(line)
            if not m:
                continue
            name, val = m.group(1), m.group(2).strip()
            if not any(k in name for k in ("MAGIC", "IOC_TYPE", "IOC_BASE", "IOCTL_BASE", "IOC_MAGIC", "CMD_BASE")):
                continue
            if "(" in val and not (val.startswith("(") and val.endswith(")")):
                continue
            v = eval_int_expr(val, {}, {})
            if v is not None:
                candidates[name].add(v)
    return {k: next(iter(vs)) for k, vs in candidates.items() if len(vs) == 1}


def extract_ioctls(src_root, tree_name, target_soc, include_all_arch, extra_srcs):
    files = list(iter_source_files(src_root, target_soc, include_all_arch))
    for ex in extra_srcs:
        if os.path.isdir(ex):
            tag = os.path.basename(os.path.abspath(ex))
            files.extend(iter_source_files(ex, target_soc, include_all_arch, prefix=f"@extra:{tag}"))
    global_c = collect_global_consts(files)

    # Also detect legacy plain-hex ioctls from standard uapi headers
    legacy_cmds = []
    macros = []
    unresolved = 0
    local_wrappers_seen = 0

    for full, rel in files:
        try:
            raw = open(full, encoding="utf-8", errors="replace").read()
        except OSError:
            continue
        is_uapi = "/uapi/" in f"/{rel}"
        is_legacy_hdr = is_uapi and any(rel.endswith(s) for s in LEGACY_UAPI_FILES)
        if "_IO" not in raw and not is_legacy_hdr and "DRM_IO" not in raw and "DISP_IO" not in raw and "MTK_IO" not in raw:
            continue

        text = join_continuations(strip_comments(raw))
        local_c = {}
        local_wrappers = dict(BUILTIN_WRAPPERS)

        # Pass 1: local constants, auto-increment enums, and local wrapper macros
        in_enum = False
        enum_next = 0
        for line in text.splitlines():
            mw = RE_DEFINE_WRAP.match(line)
            if mw:
                wname = mw.group(1)
                wdir = DIR_MAP.get(mw.group(4))
                wtyp = eval_int_expr(mw.group(5), local_c, global_c)
                if wdir is not None and wtyp is not None and wname not in local_wrappers:
                    local_wrappers[wname] = (wdir, wtyp & 0xFF, 0)
                    local_wrappers_seen += 1
                continue
            md = RE_DEFINE_CONST.match(line)
            if md:
                name, val = md.group(1), md.group(2).strip()
                if "_IO" not in val and name not in local_c:
                    local_c[name] = val
                if is_legacy_hdr:
                    mh = RE_DEFINE_HEX_LEGACY.match(line)
                    if mh:
                        hname, hval = mh.group(1), int(mh.group(2), 16)
                        if 0x0500 <= hval <= 0xFFFF:
                            lineno = text.count("\n", 0, text.find(line)) + 1
                            legacy_cmds.append({
                                "macro": hname,
                                "cmd_hex": f"0x{hval:08x}",
                                "type": (hval >> 8) & 0xFF,
                                "nr": hval & 0xFF,
                                "file": rel,
                                "line": lineno,
                                "is_uapi": True,
                                "tree": tree_name,
                            })
                continue
            if re.search(r"\benum\b", line):
                in_enum = True
                enum_next = 0
            if in_enum:
                if "}" in line:
                    in_enum = False
                    continue
                me = RE_ENUM_CONST.match(line)
                if me:
                    ename, eexpr = me.group(1), me.group(2)
                    if eexpr and "_IO" not in eexpr:
                        ev = eval_int_expr(eexpr.strip(), local_c, global_c)
                        if ev is not None:
                            local_c[ename] = ev
                            enum_next = ev + 1
                    elif not eexpr:
                        local_c[ename] = enum_next
                        enum_next += 1

        is_vendor_drv = (
            rel.startswith("@extra:")
            or rel.startswith("drivers/misc/mediatek/")
            or rel.startswith("drivers/staging/")
            or "samsung" in rel.lower()
            or "sec_" in os.path.basename(rel).lower()
            or "sm5714" in rel.lower()
            or "pn547" in rel.lower()
            or "goodix" in rel.lower()
            or "mali" in rel.lower()
            or "midgard" in rel.lower()
            or "bifrost" in rel.lower()
        )

        # Pass 2: _IO* and wrapper-macro definitions
        valid_fns = set(local_wrappers.keys()) | {"_IO", "_IOR", "_IOW", "_IOWR", "_IOC"}
        for m in RE_IOC_START.finditer(text):
            macro_name = m.group(1) or m.group(3)
            var_param = m.group(2)  # non-None for e.g. EVIOCGNAME(len)
            fn_name = m.group(4)
            if fn_name not in valid_fns:
                continue
            paren_idx = m.end() - 1
            args, _ = split_balanced_args(text, paren_idx)
            if not args:
                unresolved += 1
                continue

            if fn_name in local_wrappers:
                dnum, typ, nr_off = local_wrappers[fn_name]
                if len(args) < 1:
                    unresolved += 1
                    continue
                nr = eval_int_expr(args[0], local_c, global_c)
                if nr is None:
                    unresolved += 1
                    continue
                nr = (nr + nr_off) & 0xFF
                struct_arg = args[1].strip() if len(args) >= 2 and dnum != 0 else ""
                ioc_kind = fn_name
            elif fn_name == "_IOC":
                if len(args) < 4:
                    unresolved += 1
                    continue
                dexpr = args[0].strip()
                if dexpr in ("_IOC_NONE", "0"):
                    dnum = 0
                elif dexpr in ("_IOC_WRITE", "1"):
                    dnum = 1
                elif dexpr in ("_IOC_READ", "2"):
                    dnum = 2
                elif "_IOC_READ" in dexpr and "_IOC_WRITE" in dexpr:
                    dnum = 3
                else:
                    unresolved += 1
                    continue
                typ = eval_int_expr(args[1], local_c, global_c)
                nr = eval_int_expr(args[2], local_c, global_c)
                if typ is None or nr is None:
                    unresolved += 1
                    continue
                typ &= 0xFF
                nr &= 0xFF
                struct_arg = args[3].strip()
                ioc_kind = "_IOC"
            else:
                if len(args) < 2:
                    unresolved += 1
                    continue
                typ = eval_int_expr(args[0], local_c, global_c)
                nr = eval_int_expr(args[1], local_c, global_c)
                if typ is None or nr is None:
                    unresolved += 1
                    continue
                typ &= 0xFF
                nr &= 0xFF
                dnum = DIR_MAP[fn_name]
                struct_arg = args[2].strip() if len(args) >= 3 and dnum != 0 else ""
                ioc_kind = fn_name

            is_varlen = bool(var_param) and (var_param in struct_arg or "[" in struct_arg)
            if dnum == 0:
                size64, size32, size_src = 0, 0, "none"
            elif is_varlen:
                size64, size32, size_src = None, None, "varlen"
            else:
                size64, size_src = estimate_arg_size(struct_arg, PRIMITIVE_SIZES_64)
                size32, _ = estimate_arg_size(struct_arg, PRIMITIVE_SIZES_32)
            cmd_hex = None
            if size64 is not None:
                cmd = (dnum << 30) | ((size64 & 0x3FFF) << 16) | (typ << 8) | nr
                cmd_hex = f"0x{cmd:08x}"
            lineno = text.count("\n", 0, m.start()) + 1
            macros.append({
                "macro": macro_name,
                "ioc_kind": ioc_kind,
                "dir_num": dnum,
                "dir": {0: "NONE", 1: "W", 2: "R", 3: "RW"}[dnum],
                "type": typ,
                "magic_hex": f"0x{typ:02x}",
                "magic_chr": chr(typ) if 0x20 <= typ <= 0x7E else "",
                "nr": nr,
                "size": size64,
                "size32": size32,
                "size_source": size_src or "unresolved",
                "is_varlen": is_varlen,
                "compat32_diff": (size64 is not None and size32 is not None and size64 != size32),
                "struct_arg": struct_arg,
                "cmd_hex": cmd_hex,
                "file": rel,
                "line": lineno,
                "is_uapi": is_uapi,
                "is_vendor_drv": is_vendor_drv,
                "tree": tree_name,
            })

    dedup = {}
    for entry in macros:
        dedup[(entry["macro"], entry["file"], entry["line"])] = entry
    entries = list(dedup.values())

    ldedup = {}
    for le in legacy_cmds:
        ldedup[(le["macro"], le["cmd_hex"], le["file"])] = le
    legacy_entries = list(ldedup.values())

    by_dtn = collections.defaultdict(list)
    by_cmd = collections.defaultdict(list)
    for idx, e in enumerate(entries):
        by_dtn[f"{e['dir_num']}:{e['type']}:{e['nr']}"].append(idx)
        if e["cmd_hex"]:
            by_cmd[e["cmd_hex"]].append(idx)

    legacy_by_cmd = collections.defaultdict(list)
    for idx, le in enumerate(legacy_entries):
        legacy_by_cmd[le["cmd_hex"]].append(idx)

    return {
        "tree": tree_name,
        "src_root": os.path.abspath(src_root),
        "extra_srcs": [os.path.abspath(x) for x in extra_srcs],
        "target_soc": target_soc or "all",
        "files_scanned": len(files),
        "global_consts_unique": len(global_c),
        "local_wrappers_seen": local_wrappers_seen,
        "macros_resolved": len(entries),
        "macros_unresolved": unresolved,
        "macros_with_size": sum(1 for e in entries if e["size"] is not None),
        "macros_varlen": sum(1 for e in entries if e["is_varlen"]),
        "legacy_cmds_count": len(legacy_entries),
        "macros": entries,
        "legacy_cmds": legacy_entries,
        "by_dtn": dict(by_dtn),
        "by_cmd": dict(by_cmd),
        "legacy_by_cmd": dict(legacy_by_cmd),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--tree", required=True)
    ap.add_argument("--mtk-soc", default="mt6768")
    ap.add_argument("--extra-src", action="append", default=[])
    ap.add_argument("--all-arch", action="store_true")
    args = ap.parse_args()

    if not os.path.isdir(args.src):
        sys.exit(f"missing source dir: {args.src}")
    data = extract_ioctls(args.src, args.tree, args.mtk_soc or None, args.all_arch, args.extra_src)
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(data, f, separators=(",", ":"))
    print(
        f"[{args.tree}] files={data['files_scanned']} resolved={data['macros_resolved']} "
        f"with_size={data['macros_with_size']} varlen={data['macros_varlen']} "
        f"legacy={data['legacy_cmds_count']} wrappers={data['local_wrappers_seen']} "
        f"unresolved={data['macros_unresolved']} -> {args.out}"
    )


if __name__ == "__main__":
    main()
