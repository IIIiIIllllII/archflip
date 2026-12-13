#!/bin/bash
# ==============================================================================
# archflip — MANUAL-ONLY Heimdall Flash Helper for samsung-b2q (SM-F711N)
# ==============================================================================
# HARD SAFETY CONSTRAINTS:
#   - NEVER executed automatically by agents. Run manually after reviewing.
#   - NEVER touches protected partitions: efs, persist, modem, param, xbl.
#   - Does NOT zero DTBO (built-in DTB workflow keeps stock DTBO intact so
#     Samsung ABL boots cleanly without bouncing to Download Mode).
#
# Usage (Device in Samsung Download Mode: Vol Up + Vol Down + USB):
#   sudo scripts/device/flash_b2q_heimdall.sh \
#     --boot out/archflip-boot.img \
#     [--userdata out/archflip-rootfs.img] \
#     --confirm-flash
# ==============================================================================
set -euo pipefail

BOOT_IMG=""
USERDATA_IMG=""
CONFIRM="0"

while [ "$#" -gt 0 ]; do
	case "$1" in
		--boot) BOOT_IMG="$2"; shift 2 ;;
		--userdata) USERDATA_IMG="$2"; shift 2 ;;
		--confirm-flash) CONFIRM="1"; shift 1 ;;
		*) echo "Unknown arg: $1" >&2; exit 1 ;;
	esac
done

if [ -z "$BOOT_IMG" ] && [ -z "$USERDATA_IMG" ]; then
	echo "Usage: $0 [--boot <boot.img>] [--userdata <rootfs.img>] --confirm-flash" >&2
	exit 1
fi

ARGS=()
if [ -n "$BOOT_IMG" ]; then
	[ -f "$BOOT_IMG" ] || { echo "ERROR: Boot image not found: $BOOT_IMG" >&2; exit 1; }
	ARGS+=(--BOOT "$BOOT_IMG")
fi
if [ -n "$USERDATA_IMG" ]; then
	[ -f "$USERDATA_IMG" ] || { echo "ERROR: Userdata image not found: $USERDATA_IMG" >&2; exit 1; }
	ARGS+=(--USERDATA "$USERDATA_IMG")
fi

if ! command -v heimdall >/dev/null 2>&1; then
	echo "ERROR: heimdall not found in PATH." >&2
	exit 1
fi

echo "=================================================================="
echo "READY TO FLASH (samsung-b2q via Heimdall)"
[ -n "$BOOT_IMG" ] && echo "  BOOT     : $BOOT_IMG"
[ -n "$USERDATA_IMG" ] && echo "  USERDATA : $USERDATA_IMG"
echo "  DTBO     : UNTOUCHED (stock DTBO preserved for built-in DTB)"
echo "  PROTECTED PARTITIONS UNTOUCHED: efs, persist, modem, param, xbl"
echo "=================================================================="

if [ "$CONFIRM" != "1" ]; then
	echo "DRY RUN ONLY (pass --confirm-flash to execute):"
	echo "  heimdall flash ${ARGS[*]}"
	exit 0
fi

heimdall flash "${ARGS[@]}"
