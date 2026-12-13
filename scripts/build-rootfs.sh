#!/bin/bash
# ==============================================================================
# archflip — Arch Linux ARM (aarch64) RootFS Image Builder for samsung-b2q
# ==============================================================================
# Builds an ext4 rootfs image rootlessly using fakeroot + bsdtar + mkfs.ext4 -d.
#
# Usage:
#   scripts/build-rootfs.sh \
#     --tarball <build/ArchLinuxARM-aarch64-latest.tar.gz> \
#     --output <out/archflip-rootfs.img> \
#     [--size 3G] \
#     [--modules <build/kernel/modroot/lib/modules>]
# ==============================================================================
set -euo pipefail

HERE=$(dirname "$(realpath "$0")")
REPO=$(realpath "$HERE/..")

TARBALL=""
OUTPUT=""
SIZE="3G"
MODULES_DIR=""

while [ "$#" -gt 0 ]; do
	case "$1" in
		--tarball) TARBALL="$2"; shift 2 ;;
		--output) OUTPUT="$2"; shift 2 ;;
		--size) SIZE="$2"; shift 2 ;;
		--modules) MODULES_DIR="$2"; shift 2 ;;
		*) echo "Unknown arg: $1" >&2; exit 1 ;;
	esac
done

if [ -z "$TARBALL" ] || [ -z "$OUTPUT" ]; then
	echo "Usage: $0 --tarball <ArchLinuxARM-aarch64-latest.tar.gz> --output <out/archflip-rootfs.img> [--size 3G] [--modules <dir>]" >&2
	exit 1
fi

TARBALL=$(realpath "$TARBALL")
OUTPUT=$(realpath -m "$OUTPUT")
[ -n "$MODULES_DIR" ] && MODULES_DIR=$(realpath "$MODULES_DIR")

if [ "$(id -u)" -ne 0 ]; then
	exec fakeroot -- "$0" --tarball "$TARBALL" --output "$OUTPUT" --size "$SIZE" \
		${MODULES_DIR:+--modules "$MODULES_DIR"}
fi

mkdir -p "$(dirname "$OUTPUT")"
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT

echo "[archflip-rootfs] Extracting $TARBALL into staging dir..."
bsdtar -xpf "$TARBALL" -C "$STAGE"

echo "[archflip-rootfs] Applying archflip rootfs overlay..."
cp -a "$REPO/rootfs/." "$STAGE/"
chown -R 0:0 "$STAGE/etc/modules-load.d" "$STAGE/etc/systemd" "$STAGE/etc/NetworkManager" \
	"$STAGE/etc/udev" "$STAGE/etc/hostname" "$STAGE/etc/fstab" "$STAGE/usr/local/bin" 2>/dev/null || true
chmod 755 "$STAGE/usr/local/bin/archflip-gadget-bind" \
	"$STAGE/usr/local/bin/archflip-on-unfold" \
	"$STAGE/usr/local/bin/archflip-on-fold"

echo "[archflip-rootfs] Cross-compiling archflip-hinge-tty for aarch64..."
GCC_LIB_DIR=$(echo "$STAGE"/usr/lib/gcc/aarch64-unknown-linux-gnu/* | awk '{print $1}')
if [ -d "$GCC_LIB_DIR" ]; then
	clang --target=aarch64-linux-gnu --sysroot="$STAGE" -fuse-ld=lld \
		-B"$GCC_LIB_DIR" -L"$GCC_LIB_DIR" \
		-O2 -Wall -Wextra -Werror \
		"$REPO/packages/archflip-hinge-tty/archflip-hinge-tty.c" \
		-o "$STAGE/usr/bin/archflip-hinge-tty"
else
	# Fallback when base tarball has glibc crt1.o/libc.so without gcc lib dir
	clang --target=aarch64-linux-gnu --sysroot="$STAGE" \
		-O2 -fPIE -Wall -Wextra -Werror -c \
		"$REPO/packages/archflip-hinge-tty/archflip-hinge-tty.c" \
		-o "$STAGE/tmp/archflip-hinge-tty.o"
	ld.lld --sysroot="$STAGE" -pie -dynamic-linker /lib/ld-linux-aarch64.so.1 \
		"$STAGE/usr/lib/Scrt1.o" "$STAGE/usr/lib/crti.o" \
		"$STAGE/tmp/archflip-hinge-tty.o" \
		-L"$STAGE/usr/lib" -lc "$STAGE/usr/lib/crtn.o" \
		-o "$STAGE/usr/bin/archflip-hinge-tty"
	rm -f "$STAGE/tmp/archflip-hinge-tty.o"
fi
chown 0:0 "$STAGE/usr/bin/archflip-hinge-tty"
chmod 755 "$STAGE/usr/bin/archflip-hinge-tty"
readelf -h "$STAGE/usr/bin/archflip-hinge-tty" | grep -E 'Class:|Machine:|Type:'

install -Dm644 "$REPO/packages/archflip-hinge-tty/hinge.conf" \
	"$STAGE/etc/archflip/hinge.conf"
install -Dm644 "$REPO/packages/archflip-hinge-tty/archflip-hinge-tty.service" \
	"$STAGE/usr/lib/systemd/system/archflip-hinge-tty.service"

if [ -n "$MODULES_DIR" ]; then
	echo "[archflip-rootfs] Installing kernel modules from $MODULES_DIR..."
	mkdir -p "$STAGE/usr/lib/modules"
	cp -a "$MODULES_DIR/." "$STAGE/usr/lib/modules/"
	chown -R 0:0 "$STAGE/usr/lib/modules"
fi

# Enable systemd services: usb0 networking, hinge daemon, tty1/tty2 + USB serial getty
mkdir -p "$STAGE/etc/systemd/system/multi-user.target.wants" \
	"$STAGE/etc/systemd/system/getty.target.wants"
ln -sf /usr/lib/systemd/system/systemd-networkd.service \
	"$STAGE/etc/systemd/system/multi-user.target.wants/systemd-networkd.service"
ln -sf /usr/lib/systemd/system/archflip-hinge-tty.service \
	"$STAGE/etc/systemd/system/multi-user.target.wants/archflip-hinge-tty.service"
ln -sf /usr/lib/systemd/system/getty@.service \
	"$STAGE/etc/systemd/system/getty.target.wants/getty@tty1.service"
ln -sf /usr/lib/systemd/system/getty@.service \
	"$STAGE/etc/systemd/system/getty.target.wants/getty@tty2.service"
ln -sf /usr/lib/systemd/system/serial-getty@.service \
	"$STAGE/etc/systemd/system/getty.target.wants/serial-getty@ttyGS0.service"

echo "[archflip-rootfs] Building $SIZE ext4 image at $OUTPUT..."
rm -f "$OUTPUT"
truncate -s "$SIZE" "$OUTPUT"
mkfs.ext4 -F -L archflip -d "$STAGE" "$OUTPUT"
ls -lh "$OUTPUT"
echo "[archflip-rootfs] Done: $OUTPUT"
