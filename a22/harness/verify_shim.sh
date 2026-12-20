#!/bin/sh
# Gate 1 — Static & ABI verifier for a single shim subdir under a22/shims/.
# Usage: harness/verify_shim.sh <subsys>
# Checks:
#   1. W=1 out-of-tree build against linux-mt6768 (zero errors, zero warnings, zero modpost undefs)
#   2. Style rules: no '//' comments outside SPDX line 1, no VLAs, no BUG(), no deprecated 4.14 APIs
#   3. ABI asserts: counts MTK_SHIM_ASSERT_IOCTL_SIZE / _Static_assert vs implemented ioctl cases
#   4. modinfo license/vermagic check
set -eu

SUBSYS="${1:-}"
if [ -z "$SUBSYS" ]; then
	echo "Usage: $0 <subsys>" >&2
	exit 2
fi

A22="$(cd "$(dirname "$0")/.." && pwd)"
SDIR="$A22/shims/$SUBSYS"
if [ ! -d "$SDIR" ]; then
	echo "Missing shim dir: $SDIR" >&2
	exit 2
fi

FAIL=0
echo "=== [Gate 1] Verifying shim: $SUBSYS ==="

echo "[1/4] W=1 build check..."
BUILD_OUT="$(make -C "$A22/shims" SUBSYS="$SUBSYS" W=1 2>&1)" || {
	echo "$BUILD_OUT" | head -n 45
	echo "[FAIL] Build failed"
	exit 1
}
echo "$BUILD_OUT" | head -n 45
if echo "$BUILD_OUT" | grep -qE "WARNING:|warning:|ERROR:"; then
	echo "[FAIL] Warnings or errors present in W=1 build"
	FAIL=1
else
	echo "[PASS] Clean W=1 build"
fi

echo "[2/4] Source rules check..."
BAD_STYLE="$(python3 - "$SDIR" <<'EOF'
import os, re, sys
sdir = sys.argv[1]
bad = []
pats = [
    (r"\bof_gpio\.h\b", "deprecated of_gpio.h"),
    (r"\bhrtimer_init\b", "deprecated hrtimer_init (use hrtimer_setup)"),
    (r"\bioremap_nocache\b", "removed ioremap_nocache (use ioremap)"),
    (r"\bdo_gettimeofday\b", "removed do_gettimeofday (use ktime_get_real_ts64)"),
    (r"\bwake_lock\b", "removed wake_lock (use wakeup_source)"),
    (r"\bclass_create\s*\([^,]+,", "2-arg class_create (removed in 6.4+)"),
    (r"\bstrlcpy\b", "removed strlcpy (use strscpy)"),
    (r"\bBUG\s*\(", "BUG() call"),
    (r"\binit_timer\b", "removed init_timer (use timer_setup)"),
]
for fn in sorted(os.listdir(sdir)):
    if not fn.endswith((".c", ".h")):
        continue
    p = os.path.join(sdir, fn)
    for i, line in enumerate(open(p, encoding="utf-8", errors="replace"), 1):
        if i == 1 and "SPDX-License-Identifier" in line:
            continue
        stripped = re.sub(r'"(?:\\.|[^"\\])*"', '""', line)
        if "//" in stripped:
            bad.append(f"{fn}:{i}: // comment")
        for pat, msg in pats:
            if re.search(pat, stripped):
                bad.append(f"{fn}:{i}: {msg}")
print("\n".join(bad))
EOF
)"
if [ -n "$BAD_STYLE" ]; then
	echo "$BAD_STYLE"
	echo "[FAIL] Style/API violations found"
	FAIL=1
else
	echo "[PASS] Style/API rules clean"
fi

echo "[3/4] ABI _Static_assert check..."
ASSERTS="$(grep -rnE "MTK_SHIM_ASSERT_IOCTL_SIZE|_Static_assert" "$SDIR" --include='*.c' --include='*.h' | wc -l)"
CASES="$(grep -rnE "^\s*case\s+[A-Z0-9_]+:" "$SDIR" --include='*.c' | wc -l)"
echo "  _Static_assert count=$ASSERTS  switch case count=$CASES"
if [ "$CASES" -gt 0 ] && [ "$ASSERTS" -eq 0 ]; then
	echo "[WARN] Found switch cases with zero _Static_assert checks"
fi

echo "[4/5] .ko artifact check..."
KOS="$(find "$SDIR" -maxdepth 1 -name '*.ko')"
if [ -z "$KOS" ]; then
	echo "[FAIL] No .ko produced in $SDIR"
	FAIL=1
else
	for k in $KOS; do
		echo "  $k ($(du -h "$k" | cut -f1))"
		if command -v modinfo >/dev/null 2>&1; then
			modinfo "$k" | grep -E "^(filename|vermagic|license|depends):" || true
		fi
	done
	echo "[PASS] .ko artifacts present"
fi

echo "[5/5] Userspace smoke test check..."
if [ -f "$SDIR/tests/Makefile" ]; then
	TEST_OUT="$(make -C "$SDIR/tests" clean all 2>&1)" || {
		echo "$TEST_OUT" | head -n 45
		echo "[FAIL] Smoke test build failed"
		FAIL=1
	}
	if [ -n "$TEST_OUT" ]; then
		echo "$TEST_OUT" | head -n 20
	fi
	for tb in "$SDIR/tests/"test_*; do
		[ -f "$tb" ] && [ -x "$tb" ] || continue
		case "$tb" in *.c|*.h|*.o) continue ;; esac
		INFO="$(file "$tb")"
		echo "  $INFO"
		if ! echo "$INFO" | grep -qE "ARM aarch64.*statically linked"; then
			echo "[FAIL] $tb is not a static ARM aarch64 binary!"
			FAIL=1
		fi
	done
	[ "$FAIL" -eq 0 ] && echo "[PASS] Smoke test built (static ARM aarch64)"
else
	echo "[FAIL] Missing $SDIR/tests/Makefile (every shim must ship tests/test_<subsys>.c)"
	FAIL=1
fi

[ "$FAIL" -eq 0 ] && echo "=== [Gate 1] PASS: $SUBSYS ===" || { echo "=== [Gate 1] FAIL: $SUBSYS ==="; exit 1; }
