#!/bin/bash
# ==============================================================================
# archflip — Boot Image & Empty DTBO Packager for samsung-b2q (SM-F711N)
# ==============================================================================
# ZERO-HALLUCINATION DESIGN:
#   - Does NOT guess Samsung boot header parameters. Pass --stock-boot <boot.img>
#     (backed up manually from /dev/block/by-name/boot) so header_version,
#     pagesize, os_version, and os_patch_level are extracted verbatim via
#     unpack_bootimg, OR pass explicit overrides.
#   - Generates dtbo-empty-25165824.img matching the verified dtbo partition size
#     (25165824 bytes from dumps/extracted/b2q_dump/partitions/layout.txt).
#
# Usage:
#   scripts/mkboot-b2q.sh \
#     --image build/kernel/out/arch/arm64/boot/Image.gz \
#     --dtb build/kernel/out/arch/arm64/boot/dts/qcom/sm8350-samsung-b2q.dtb \
#     --ramdisk out/initramfs.gz \
#     --stock-boot dumps/stock_boot.img \
#     --output out/archflip-boot.img \
#     [--cmdline "console=tty0 clk_ignore_unused pd_ignore_unused"]
# ==============================================================================
set -euo pipefail

IMAGE=""
DTB=""
RAMDISK=""
STOCK_BOOT=""
OUTPUT=""
CMDLINE="console=tty0 clk_ignore_unused pd_ignore_unused"
DTBO_BYTES=25165824

while [ "$#" -gt 0 ]; do
	case "$1" in
		--image) IMAGE="$2"; shift 2 ;;
		--dtb) DTB="$2"; shift 2 ;;
		--ramdisk) RAMDISK="$2"; shift 2 ;;
		--stock-boot) STOCK_BOOT="$2"; shift 2 ;;
		--output) OUTPUT="$2"; shift 2 ;;
		--cmdline) CMDLINE="$2"; shift 2 ;;
		--dtbo-bytes) DTBO_BYTES="$2"; shift 2 ;;
		*) echo "Unknown arg: $1" >&2; exit 1 ;;
	esac
done

if [ -z "$IMAGE" ] || [ -z "$DTB" ] || [ -z "$RAMDISK" ] || [ -z "$STOCK_BOOT" ] || [ -z "$OUTPUT" ]; then
	echo "Usage: $0 --image <Image.gz> --dtb <b2q.dtb> --ramdisk <initramfs.gz> --stock-boot <stock_boot.img> --output <out/boot.img>" >&2
	exit 1
fi

for f in "$IMAGE" "$DTB" "$RAMDISK" "$STOCK_BOOT"; do
	[ -f "$f" ] || { echo "ERROR: Missing file: $f" >&2; exit 1; }
done

mkdir -p "$(dirname "$OUTPUT")"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

echo "[archflip-mkboot] Inspecting stock boot.img header via unpack_bootimg..."
INFO=$(unpack_bootimg --boot_img "$STOCK_BOOT" --out "$TMP/stock")
echo "$INFO"

HDR_VER=$(echo "$INFO" | awk -F': ' '/boot image header version/{print $2}' | tr -d '[:space:]')
OS_VER=$(echo "$INFO" | awk -F': ' '/os version/{print $2}' | tr -d '[:space:]')
OS_PATCH=$(echo "$INFO" | awk -F': ' '/os patch level/{print $2}' | tr -d '[:space:]')
PAGESIZE=$(echo "$INFO" | awk -F': ' '/page size/{print $2}' | tr -d '[:space:]')

if [ -z "$HDR_VER" ]; then
	echo "ERROR: Could not parse header version from $STOCK_BOOT" >&2
	exit 1
fi

echo "[archflip-mkboot] Using kernel image directly (built-in DTB enabled for header_version=$HDR_VER)..."
KERNEL_IN="$IMAGE"
if [ "$HDR_VER" -le 2 ]; then
	cat "$IMAGE" "$DTB" > "$TMP/Image.gz-dtb"
	KERNEL_IN="$TMP/Image.gz-dtb"
fi

MK_ARGS=(
	--header_version "$HDR_VER"
	--kernel "$KERNEL_IN"
	--ramdisk "$RAMDISK"
	--cmdline "$CMDLINE"
	--output "$OUTPUT"
)
[ -n "$OS_VER" ] && MK_ARGS+=(--os_version "$OS_VER")
[ -n "$OS_PATCH" ] && MK_ARGS+=(--os_patch_level "$OS_PATCH")
if [ "$HDR_VER" -le 2 ] && [ -n "$PAGESIZE" ]; then
	MK_ARGS+=(--pagesize "$PAGESIZE")
fi

echo "[archflip-mkboot] Running mkbootimg (header_version=$HDR_VER)..."
mkbootimg "${MK_ARGS[@]}"

if command -v avbtool >/dev/null 2>&1; then
	BOOT_PART_SIZE=$(stat -c '%s' "$STOCK_BOOT")
	AVB_KEY="$(dirname "$OUTPUT")/../build/avb_key.pem"
	mkdir -p "$(dirname "$AVB_KEY")"
	if [ ! -f "$AVB_KEY" ]; then
		echo "[archflip-mkboot] Generating 4096-bit RSA AVB signing key at $AVB_KEY..."
		openssl genrsa -out "$AVB_KEY" 4096 2>/dev/null
	fi
	echo "[archflip-mkboot] Appending SEANDROIDENFORCE + SHA256_RSA4096 AVB hash footer (partition_size=$BOOT_PART_SIZE)..."
	printf 'SEANDROIDENFORCE' >> "$OUTPUT"
	avbtool add_hash_footer \
		--image "$OUTPUT" \
		--partition_name boot \
		--partition_size "$BOOT_PART_SIZE" \
		--hash_algorithm sha256 \
		--algorithm SHA256_RSA4096 \
		--key "$AVB_KEY"
	avbtool info_image --image "$OUTPUT"
fi

EMPTY_DTBO="$(dirname "$OUTPUT")/dtbo-empty-${DTBO_BYTES}.img"
truncate -s 0 "$EMPTY_DTBO"
truncate -s "$DTBO_BYTES" "$EMPTY_DTBO"

ls -lh "$OUTPUT" "$EMPTY_DTBO"
echo "[archflip-mkboot] Ready for manual review and Heimdall flashing via scripts/device/flash_b2q_heimdall.sh"
