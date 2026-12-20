#!/bin/sh
# Gate 2 — Software runtime check helper (QEMU aarch64 virt, non-MMIO shims).
# Usage: harness/qemu_test_shim.sh <path/to/shim.ko>
set -eu

KO="${1:-}"
if [ -z "$KO" ] || [ ! -f "$KO" ]; then
	echo "Usage: $0 <path/to/shim.ko>" >&2
	exit 2
fi

if ! command -v qemu-system-aarch64 >/dev/null 2>&1; then
	echo "ERROR: qemu-system-aarch64 not found" >&2
	exit 1
fi

A22="$(cd "$(dirname "$0")/.." && pwd)"
IMAGE="$A22/../arch/arm64/boot/Image"
INITRD="$A22/harness/alpine-a22-rootfs/ramdisk-new.cpio.gz"

echo "=== [Gate 2] Inputs ==="
echo "  ko:     $KO"
echo "  Image:  $IMAGE ($( [ -f "$IMAGE" ] && echo present || echo MISSING ))"
echo "  initrd: $INITRD ($( [ -f "$INITRD" ] && echo present || echo MISSING ))"
echo "Note: build a small QEMU test initrd containing $KO + userspace ioctl test to run headless insmod/rmmod."
echo "Command template:"
echo "  qemu-system-aarch64 -M virt -cpu cortex-a55 -m 1024 -nographic -kernel $IMAGE -initrd <test.cpio.gz> -append 'console=ttyAMA0 panic=-1'"
