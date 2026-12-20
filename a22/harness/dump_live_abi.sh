#!/bin/sh
# Snapshot live ABI node existence + mtk_shim_core trap log from the phone.
# Usage: harness/dump_live_abi.sh [host]
# Writes: tracker/live_abi.txt and tracker/live_traps.txt
set -eu

HOST="${1:-172.16.42.1}"
A22="$(cd "$(dirname "$0")/.." && pwd)"
LIST="$A22/tracker/audit_nodes.txt"
OUT_NODES="$A22/tracker/live_abi.txt"
OUT_TRAPS="$A22/tracker/live_traps.txt"
LOCK="/tmp/a22_phone_mutex.lock"

[ -r "$LIST" ] || { echo "run tracker/abi_tracker.py first (writes $LIST)" >&2; exit 1; }

exec 9>"$LOCK"
flock -n 9 || {
	echo "ERROR: another agent/process holds $LOCK (hardware mutex)." >&2
	exit 1
}

ssh -o StrictHostKeyChecking=no "root@$HOST" \
	'while read p; do [ -e "$p" ] && echo "PRESENT $p" || echo "ABSENT $p"; done' \
	< "$LIST" > "$OUT_NODES"

ssh -o StrictHostKeyChecking=no "root@$HOST" \
	'if [ -r /sys/kernel/mtk_shim/traps ]; then echo "# subsystems"; cat /sys/kernel/mtk_shim/subsystems; echo "# traps"; cat /sys/kernel/mtk_shim/traps; else echo "# mtk_shim_core not loaded"; fi' \
	> "$OUT_TRAPS"

echo "Wrote $OUT_NODES ($(wc -l < "$OUT_NODES") lines) and $OUT_TRAPS ($(wc -l < "$OUT_TRAPS") lines)"
