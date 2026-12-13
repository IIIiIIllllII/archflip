#!/bin/bash
# Builds archflip bring-up initramfs:
#   initramfs/build.sh <static-aarch64-busybox> <output.gz>
set -euo pipefail

if [ "$#" -ne 2 ]; then
	echo "Usage: $0 <static-aarch64-busybox> <output.gz>" >&2
	exit 1
fi

HERE=$(dirname "$(realpath "$0")")
BUSYBOX=$(realpath "$1")
OUTPUT=$(realpath -m "$2")
ROOT=$(mktemp -d)
trap 'rm -rf "$ROOT"' EXIT

mkdir -p "$ROOT"/{bin,sbin,usr/bin,usr/sbin,dev,etc,mnt,proc,run,sys,tmp,config}
install -m 755 "$BUSYBOX" "$ROOT/bin/busybox"
install -m 755 "$HERE/init" "$ROOT/init"

# Optional Phase 2 bring-up DRM modules (if present in build/kernel/out)
OUT_K="$HERE/../build/kernel/out"
mkdir -p "$ROOT/lib/modules"
for ko in \
	"$OUT_K/drivers/gpu/drm/display/drm_dp_aux_bus.ko" \
	"$OUT_K/drivers/gpu/drm/display/drm_display_helper.ko" \
	"$OUT_K/drivers/gpu/drm/scheduler/gpu-sched.ko" \
	"$OUT_K/sound/soc/codecs/snd-soc-hdmi-codec.ko" \
	"$OUT_K/drivers/gpu/drm/panel/panel-samsung-s6e3had-amf670za01.ko" \
	"$OUT_K/drivers/gpu/drm/panel/panel-samsung-s6e36w3-amb190zb01.ko" \
	"$OUT_K/drivers/gpu/drm/msm/msm.ko"; do
	[ -f "$ko" ] && cp "$ko" "$ROOT/lib/modules/"
done

mkdir -p "$(dirname "$OUTPUT")"
(cd "$ROOT" && find . | cpio -o -H newc --quiet --owner 0:0 | gzip -9) > "$OUTPUT"
ls -lh "$OUTPUT"
