#!/bin/sh
# Stage built shims, static musl smoke tests, a22-dump-stats, and a22-test-shims
# into a copy of the Alpine rootfs and pack a new initramfs cpio.gz.
#
# Usage:
#   harness/package_shims_initramfs.sh [--out ramdisk-shims.cpio.gz] [--stage-only]
#
# Does NOT overwrite alpine-a22-rootfs/ramdisk-new.cpio.gz unless explicitly passed.
set -eu

A22="$(cd "$(dirname "$0")/.." && pwd)"
ALPINE="$A22/harness/alpine-a22-rootfs"
ROOTFS="$ALPINE/rootfs"
OUT="$ALPINE/ramdisk-shims.cpio.gz"
STAGE_ONLY=0
NO_BUILD=0
WITH_EXT=0
USE_XZ=0

while [ $# -gt 0 ]; do
	case "$1" in
	--out) OUT="$2"; shift 2 ;;
	--stage-only) STAGE_ONLY=1; shift ;;
	--no-build) NO_BUILD=1; shift ;;
	--with-ext) WITH_EXT=1; shift ;;
	--xz) USE_XZ=1; OUT="$ALPINE/ramdisk-shims.cpio.xz"; shift ;;
	*) echo "Unknown arg: $1" >&2; exit 2 ;;
	esac
done

[ -d "$ROOTFS" ] || { echo "Missing Alpine rootfs: $ROOTFS" >&2; exit 1; }

if [ "$NO_BUILD" -eq 0 ]; then
	echo "==> Building enabled shims..."
	make -C "$A22/shims" W=1
	echo "==> Building static musl shim smoke tests..."
	for tm in "$A22/shims/"*/tests/Makefile; do
		[ -f "$tm" ] || continue
		echo "  -> $(dirname "$tm")"
		make -C "$(dirname "$tm")"
	done
fi

STAGE="$(mktemp -d /tmp/a22-rootfs-stage.XXXXXX)"
trap 'rm -rf "$STAGE"' EXIT

echo "==> Copying Alpine rootfs into staging dir $STAGE..."
cp -a "$ROOTFS/." "$STAGE/"

mkdir -p "$STAGE/lib/modules/a22-shims" "$STAGE/usr/local/bin" "$STAGE/etc/a22"

STRIP="$(command -v llvm-strip || command -v aarch64-linux-gnu-strip || true)"

echo "==> Installing .ko shims (stripped --strip-unneeded)..."
KO_COUNT=0
for ko in "$A22/shims/"*/*.ko; do
	[ -f "$ko" ] || continue
	dest="$STAGE/lib/modules/a22-shims/$(basename "$ko")"
	cp -f "$ko" "$dest"
	[ -n "$STRIP" ] && "$STRIP" --strip-unneeded "$dest"
	KO_COUNT=$((KO_COUNT + 1))
done
echo "  installed $KO_COUNT shim .ko module(s)"

EXT_COUNT=0
if [ "$WITH_EXT" -eq 1 ]; then
	echo "==> Installing stripped ext-modules .ko (--strip-unneeded)..."
	mkdir -p "$STAGE/lib/modules/a22-ext"
	for ko in \
		"$A22/ext-modules/connsys/connfem/connfem.ko" \
		"$A22/ext-modules/connsys/common/wmt_drv.ko" \
		"$A22/ext-modules/connsys/bt/bt_drv_connac1x.ko" \
		"$A22/ext-modules/connsys/wlan/adaptor/wmt_chrdev_wifi.ko" \
		"$A22/ext-modules/connsys/wlan/core/wlan_drv_gen4m.ko" \
		"$A22/ext-modules/mali_kbase/mali_kbase.ko"; do
		[ -f "$ko" ] || continue
		dest="$STAGE/lib/modules/a22-ext/$(basename "$ko")"
		cp -f "$ko" "$dest"
		[ -n "$STRIP" ] && "$STRIP" --strip-unneeded "$dest"
		EXT_COUNT=$((EXT_COUNT + 1))
	done
	echo "  installed $EXT_COUNT stripped ext .ko module(s)"
fi

echo "==> Installing static aarch64 smoke tests (stripped --strip-all)..."
TEST_COUNT=0
for t in "$A22/shims/"*/tests/test_* \
	 $( [ "$WITH_EXT" -eq 1 ] && echo "$A22/ext-modules/connsys/"*/tests/test_* "$A22/ext-modules/mali_kbase/tests/test_"* ); do
	[ -f "$t" ] && [ -x "$t" ] || continue
	case "$t" in
	*.c|*.h|*.o) continue ;;
	esac
	dest="$STAGE/usr/local/bin/$(basename "$t")"
	cp -f "$t" "$dest"
	[ -n "$STRIP" ] && "$STRIP" --strip-all "$dest"
	chmod 0755 "$dest"
	TEST_COUNT=$((TEST_COUNT + 1))
done
echo "  installed $TEST_COUNT test binary(ies)"

echo "==> Installing a22-dump-stats, a22-test-all, audit_nodes.txt, and a22-test-shims..."
cp -f "$ALPINE/a22-dump-stats.sh" "$STAGE/usr/local/bin/a22-dump-stats"
chmod 0755 "$STAGE/usr/local/bin/a22-dump-stats"
if [ -f "$ALPINE/a22-test-all.sh" ]; then
	cp -f "$ALPINE/a22-test-all.sh" "$STAGE/usr/local/bin/a22-test-all"
	chmod 0755 "$STAGE/usr/local/bin/a22-test-all"
fi

if [ -f "$A22/tracker/audit_nodes.txt" ]; then
	cp -f "$A22/tracker/audit_nodes.txt" "$STAGE/etc/a22/audit_nodes.txt"
fi

if [ -d "$A22/ref/dump-a22/vendor/firmware" ]; then
	mkdir -p "$STAGE/vendor/firmware"
	for fw in aw8896_reg.bin aw8896_fw_e.bin aw8896_cfg.bin; do
		if [ -f "$A22/ref/dump-a22/vendor/firmware/$fw" ]; then
			cp -f "$A22/ref/dump-a22/vendor/firmware/$fw" "$STAGE/vendor/firmware/$fw"
			echo "  staged firmware: /vendor/firmware/$fw"
		fi
	done
fi

cat <<'EOF' > "$STAGE/usr/local/bin/a22-test-shims"
#!/bin/sh
# Load mtk_shim_core + all staged shims, run every static smoke test, unload cleanly,
# and assert no Oops/BUG/KASAN/WARNING appeared in dmesg.
set -u

MODDIR="/lib/modules/a22-shims"
FAIL=0
LOADED=""

DMESG_BEFORE="$(mktemp)"
dmesg > "$DMESG_BEFORE" 2>/dev/null || true

echo "=== [1/4] Loading shims ==="
if [ -f "$MODDIR/mtk_shim_core.ko" ]; then
	rmmod mtk_shim_core 2>/dev/null || true
	if insmod "$MODDIR/mtk_shim_core.ko" dummy_devs=a22_smoke_trap stub_sysfs=a22_smoke_stub; then
		echo "  [PASS] insmod mtk_shim_core.ko"
		LOADED="mtk_shim_core"
	else
		echo "  [FAIL] insmod mtk_shim_core.ko"
		FAIL=1
	fi
else
	echo "  [FAIL] $MODDIR/mtk_shim_core.ko missing"
	FAIL=1
fi

for ko in "$MODDIR"/*.ko; do
	[ -f "$ko" ] || continue
	name="$(basename "$ko" .ko)"
	[ "$name" = "mtk_shim_core" ] && continue
	rmmod "$name" 2>/dev/null || true
	if insmod "$ko"; then
		echo "  [PASS] insmod $name.ko"
		LOADED="$name $LOADED"
	else
		echo "  [FAIL] insmod $name.ko"
		FAIL=1
	fi
done

echo ""
echo "=== [2/4] Running shim smoke tests ==="
for name in test_core test_ashmem test_ccci test_disp test_ged test_ion test_isp test_sec; do
	t="/usr/local/bin/$name"
	[ -x "$t" ] || continue
	echo "--- $name ---"
	if "$t"; then
		echo "  [PASS] $name"
	else
		echo "  [FAIL] $name"
		FAIL=1
	fi
done

echo ""
echo "=== [3/4] Unloading shims (reverse order) ==="
for name in $LOADED; do
	if rmmod "$name"; then
		echo "  [PASS] rmmod $name"
	else
		echo "  [FAIL] rmmod $name"
		FAIL=1
	fi
done

echo ""
echo "=== [4/4] Checking dmesg for kernel faults ==="
DMESG_NEW="$(mktemp)"
dmesg > "$DMESG_NEW" 2>/dev/null || true
if diff -u "$DMESG_BEFORE" "$DMESG_NEW" | grep '^+' | grep -qE "Oops|BUG:|KASAN|WARNING:|Call Trace:|refcount_t|Unable to handle"; then
	echo "  [FAIL] Kernel fault detected in dmesg:"
	diff -u "$DMESG_BEFORE" "$DMESG_NEW" | grep '^+' | head -n 40
	FAIL=1
else
	echo "  [PASS] No Oops/BUG/KASAN/WARNING in dmesg"
fi
rm -f "$DMESG_BEFORE" "$DMESG_NEW"

exit "$FAIL"
EOF
chmod 0755 "$STAGE/usr/local/bin/a22-test-shims"

if [ "$STAGE_ONLY" -eq 1 ]; then
	echo "==> Stage-only check passed ($KO_COUNT .ko, $TEST_COUNT test bins)."
	exit 0
fi

echo "==> Packing $OUT..."
if [ "$USE_XZ" -eq 1 ]; then
	(cd "$STAGE" && find . -print0 | cpio --null -o -H newc 2>/dev/null | xz -9 --check=crc32 -T0 > "$OUT")
else
	(cd "$STAGE" && find . -print0 | cpio --null -o -H newc 2>/dev/null | gzip -9 > "$OUT")
fi
ls -lh "$OUT"
