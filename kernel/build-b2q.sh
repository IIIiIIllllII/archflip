#!/bin/bash
# ==============================================================================
# archflip — Linux 6.7-rc3 (sm8350-mainline) Kernel Builder for samsung-b2q
# ==============================================================================
# Integrates:
#   - kernel/dts/sm8350-samsung-b2q.dts
#   - kernel/drivers/panel-samsung-s6e3had-amf670za01.c (Main 1080x2640@120Hz DSC)
#   - kernel/drivers/panel-samsung-s6e36w3-amb190zb01.c (Cover 260x512@60Hz)
#   - refs/pmaports/.../config-postmarketos-qcom-sm8350.aarch64 + kernel/config-b2q.fragment
#
# Usage:
#   kernel/build-b2q.sh [--mode full|panels|dtbs] [--work build/kernel]
# ==============================================================================
set -euo pipefail

HERE=$(dirname "$(realpath "$0")")
REPO=$(realpath "$HERE/..")
WORK="$REPO/build/kernel"
MODE="full"
JOBS=${JOBS:-$(nproc)}

while [ "$#" -gt 0 ]; do
	case "$1" in
		--mode) MODE="$2"; shift 2 ;;
		--work) WORK=$(realpath -m "$2"); shift 2 ;;
		*) echo "Unknown arg: $1" >&2; exit 1 ;;
	esac
done

SRC="$WORK/linux"
OUT="$WORK/out"
MODROOT="$WORK/modroot"
PMOS_CFG="$REPO/refs/pmaports/device/archived/linux-postmarketos-qcom-sm8350/config-postmarketos-qcom-sm8350.aarch64"

if [ ! -f "$PMOS_CFG" ]; then
	echo "ERROR: Missing base config: $PMOS_CFG" >&2
	exit 1
fi

# Detect cross-toolchain
MK_ARGS=(ARCH=arm64 O="$OUT" -j"$JOBS")
if command -v clang >/dev/null 2>&1 && command -v ld.lld >/dev/null 2>&1; then
	MK_ARGS+=(LLVM=1 "KCFLAGS=-Wno-enum-enum-conversion")
	echo "[archflip-kernel] Toolchain: LLVM=1 (clang + ld.lld)"
elif command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
	MK_ARGS+=(CROSS_COMPILE=aarch64-linux-gnu-)
	echo "[archflip-kernel] Toolchain: aarch64-linux-gnu-gcc"
elif command -v clang >/dev/null 2>&1 && [ "$MODE" != "full" ]; then
	MK_ARGS+=(LLVM=1)
	echo "[archflip-kernel] Toolchain: clang (LLVM=1, non-linking mode: $MODE)"
else
	echo "ERROR: No complete aarch64 cross-toolchain found." >&2
	echo "Install either 'lld' (for LLVM=1 with clang) or 'aarch64-linux-gnu-gcc'." >&2
	exit 1
fi

mkdir -p "$WORK" "$OUT"

if [ ! -d "$SRC/.git" ]; then
	echo "[archflip-kernel] Cloning full sm8350-mainline kernel into $SRC..."
	git clone --depth=1 https://gitlab.com/sm8350-mainline/linux.git "$SRC"
fi

echo "[archflip-kernel] Installing samsung-b2q DTS and dual panel drivers into $SRC..."
cp "$REPO/kernel/dts/sm8350-samsung-b2q.dts" "$SRC/arch/arm64/boot/dts/qcom/"
cp "$REPO/kernel/drivers/panel-samsung-s6e3had-amf670za01.c" "$SRC/drivers/gpu/drm/panel/"
cp "$REPO/kernel/drivers/panel-samsung-s6e36w3-amb190zb01.c" "$SRC/drivers/gpu/drm/panel/"

# Wire DTS into arch/arm64/boot/dts/qcom/Makefile (idempotent)
DTS_MK="$SRC/arch/arm64/boot/dts/qcom/Makefile"
if ! grep -q 'sm8350-samsung-b2q.dtb' "$DTS_MK"; then
	printf '\ndtb-$(CONFIG_ARCH_QCOM)\t+= sm8350-samsung-b2q.dtb\n' >> "$DTS_MK"
fi

# Wire both panel drivers into drivers/gpu/drm/panel/Kconfig and Makefile (idempotent)
PANEL_KC="$SRC/drivers/gpu/drm/panel/Kconfig"
if ! grep -q 'DRM_PANEL_SAMSUNG_S6E3HAD_AMF670ZA01' "$PANEL_KC"; then
	cat >> "$PANEL_KC" <<'EOF'

config DRM_PANEL_SAMSUNG_S6E3HAD_AMF670ZA01
	tristate "Samsung S6E3HAD AMF670ZA01 1080x2640 DSI panel"
	depends on OF
	depends on DRM_MIPI_DSI
	depends on BACKLIGHT_CLASS_DEVICE
	select DRM_DISPLAY_DSC_HELPER
	help
	  Say Y here to enable support for the Samsung S6E3HAD AMF670ZA01
	  main foldable AMOLED panel used on Samsung Galaxy Z Flip3 (b2q).

config DRM_PANEL_SAMSUNG_S6E36W3_AMB190ZB01
	tristate "Samsung S6E36W3 AMB190ZB01 260x512 cover DSI panel"
	depends on OF
	depends on DRM_MIPI_DSI
	depends on BACKLIGHT_CLASS_DEVICE
	help
	  Say Y here to enable support for the Samsung S6E36W3 AMB190ZB01
	  cover AMOLED panel used on Samsung Galaxy Z Flip3 (b2q).
EOF
fi

PANEL_MK="$SRC/drivers/gpu/drm/panel/Makefile"
if ! grep -q 'panel-samsung-s6e3had-amf670za01.o' "$PANEL_MK"; then
	cat >> "$PANEL_MK" <<'EOF'
obj-$(CONFIG_DRM_PANEL_SAMSUNG_S6E3HAD_AMF670ZA01) += panel-samsung-s6e3had-amf670za01.o
obj-$(CONFIG_DRM_PANEL_SAMSUNG_S6E36W3_AMB190ZB01) += panel-samsung-s6e36w3-amb190zb01.o
EOF
fi

echo "[archflip-kernel] Merging base SM8350 config + b2q fragment..."
cp "$PMOS_CFG" "$OUT/.config"
KCONFIG_CONFIG="$OUT/.config" "$SRC/scripts/kconfig/merge_config.sh" -m -O "$OUT" "$OUT/.config" "$REPO/kernel/config-b2q.fragment"
make -C "$SRC" "${MK_ARGS[@]}" olddefconfig

case "$MODE" in
	dtbs)
		make -C "$SRC" "${MK_ARGS[@]}" qcom/sm8350-samsung-b2q.dtb
		ls -lh "$OUT/arch/arm64/boot/dts/qcom/sm8350-samsung-b2q.dtb"
		;;
	panels)
		make -C "$SRC" "${MK_ARGS[@]}" modules_prepare
		make -C "$SRC" "${MK_ARGS[@]}" W=1 \
			drivers/gpu/drm/panel/panel-samsung-s6e3had-amf670za01.o \
			drivers/gpu/drm/panel/panel-samsung-s6e36w3-amb190zb01.o
		ls -lh "$OUT/drivers/gpu/drm/panel/panel-samsung-s6e3had-amf670za01.o" \
			"$OUT/drivers/gpu/drm/panel/panel-samsung-s6e36w3-amb190zb01.o"
		;;
	full)
		make -C "$SRC" "${MK_ARGS[@]}" qcom/sm8350-samsung-b2q.dtb
		cp "$OUT/arch/arm64/boot/dts/qcom/sm8350-samsung-b2q.dtb" "$OUT/archflip-builtin.dtb"
		"$SRC/scripts/config" --file "$OUT/.config" \
			--enable ARM64_ARCHFLIP_BUILTIN_DTB \
			--set-str ARM64_ARCHFLIP_BUILTIN_DTB_PATH "$OUT/archflip-builtin.dtb"
		make -C "$SRC" "${MK_ARGS[@]}" olddefconfig
		make -C "$SRC" "${MK_ARGS[@]}" Image.gz modules
		rm -rf "$MODROOT"
		make -C "$SRC" "${MK_ARGS[@]}" modules_install INSTALL_MOD_PATH="$MODROOT" INSTALL_MOD_STRIP=1
		ls -lh "$OUT/arch/arm64/boot/Image.gz" "$OUT/arch/arm64/boot/dts/qcom/sm8350-samsung-b2q.dtb"
		echo "[archflip-kernel] Modules installed in: $MODROOT"
		;;
	*)
		echo "Unknown --mode: $MODE (expected: full|panels|dtbs)" >&2
		exit 1
		;;
esac
