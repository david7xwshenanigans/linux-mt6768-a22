#!/bin/sh
# Gate 3 — Hardware push/reload helper (STRICTLY SERIAL via flock mutex).
# Usage: harness/push_shim.sh <path/to/shim.ko> [phone_ip] [module_args]
set -eu

KO="${1:-}"
HOST="${2:-172.16.42.1}"
ARGS="${3:-}"
LOCK="/tmp/a22_phone_mutex.lock"

if [ -z "$KO" ] || [ ! -f "$KO" ]; then
	echo "Usage: $0 <path/to/shim.ko> [phone_ip] [module_args]" >&2
	exit 2
fi

MODNAME="$(basename "$KO" .ko)"
exec 9>"$LOCK"
flock -n 9 || {
	echo "ERROR: another agent/process holds $LOCK (hardware mutex)." >&2
	exit 1
}

echo "=== [Gate 3] Pushing $KO -> root@$HOST:/tmp/ ==="
scp -o StrictHostKeyChecking=no "$KO" "root@$HOST:/tmp/$(basename "$KO")"
ssh -o StrictHostKeyChecking=no "root@$HOST" "rmmod '$MODNAME' 2>/dev/null || true; insmod '/tmp/$(basename "$KO")' $ARGS && dmesg | tail -n 15"
