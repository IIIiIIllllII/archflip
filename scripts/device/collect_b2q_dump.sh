#!/system/bin/sh
# ==============================================================================
# archflip — Read-Only Hardware Ground-Truth Collector for samsung-b2q (SM8350)
# ==============================================================================
# SAFETY:
#   - Strictly READ-ONLY on hardware/system/partitions.
#   - Does NOT write to any block device or protected partition
#     (efs, persist, modem, param, xbl, boot, dtbo, etc.).
#   - Writes ONLY to /data/local/tmp/b2q_dump and /sdcard/b2q_dump.tar.gz.
#
# USAGE (Manual execution by user after review):
#   adb push scripts/device/collect_b2q_dump.sh /data/local/tmp/
#   adb shell su -c "sh /data/local/tmp/collect_b2q_dump.sh"
#   adb pull /sdcard/b2q_dump.tar.gz ./dumps/
# ==============================================================================

set -u

OUT_DIR="/data/local/tmp/b2q_dump"
ARCHIVE="/sdcard/b2q_dump.tar.gz"

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/fdt" "$OUT_DIR/sysfs" "$OUT_DIR/input" "$OUT_DIR/logs" "$OUT_DIR/partitions" "$OUT_DIR/firmware"

log() {
    printf '[archflip-dump] %s\n' "$*"
}

log "Collecting basic device identity..."
{
    echo "=== uname ==="
    uname -a
    echo "=== cmdline ==="
    cat /proc/cmdline 2>/dev/null
    echo "=== getprop (device/hardware/board/bootloader) ==="
    getprop | grep -E 'ro\.product\.|ro\.board\.|ro\.hardware|ro\.boot\.|ro\.build\.fingerprint'
} > "$OUT_DIR/device_info.txt" 2>&1

log "Collecting partition layout (read-only)..."
{
    echo "=== /dev/block/by-name ==="
    ls -la /dev/block/by-name/ 2>/dev/null
    echo "=== /proc/partitions ==="
    cat /proc/partitions 2>/dev/null
    echo "=== dtbo/boot/vendor_boot/super/userdata sizes (bytes) ==="
    for part in boot vendor_boot dtbo recovery super userdata; do
        dev="/dev/block/by-name/$part"
        if [ -e "$dev" ]; then
            printf '%-14s -> %s (%s bytes)\n' "$part" "$(readlink -f "$dev")" "$(blockdev --getsize64 "$dev" 2>/dev/null || echo unknown)"
        fi
    done
} > "$OUT_DIR/partitions/layout.txt" 2>&1

log "Collecting live Flattened Device Tree (/sys/firmware/fdt)..."
if [ -r /sys/firmware/fdt ]; then
    cp /sys/firmware/fdt "$OUT_DIR/fdt/live.dtb" 2>/dev/null || true
    ls -la "$OUT_DIR/fdt/live.dtb" > "$OUT_DIR/fdt/fdt_info.txt" 2>&1
else
    echo "/sys/firmware/fdt not readable" > "$OUT_DIR/fdt/fdt_info.txt"
fi

# Also capture key /proc/device-tree text properties for quick inspection
{
    for prop in model compatible; do
        if [ -r "/proc/device-tree/$prop" ]; then
            printf '%s: ' "$prop"
            tr '\0' '\n' < "/proc/device-tree/$prop"
            echo ""
        fi
    done
} > "$OUT_DIR/fdt/root_props.txt" 2>&1

log "Collecting display / panel / backlight sysfs info..."
{
    echo "=== /sys/class/drm ==="
    ls -la /sys/class/drm/ 2>/dev/null
    for p in /sys/class/drm/card*/*; do
        if [ -f "$p" ] && [ -r "$p" ]; then
            case "$(basename "$p")" in
                status|enabled|modes|dpms)
                    printf '%s: %s\n' "$p" "$(cat "$p" 2>/dev/null | tr '\n' ' ')"
                    ;;
            esac
        fi
    done

    echo "=== /sys/class/lcd (Samsung panel nodes) ==="
    ls -la /sys/class/lcd/ 2>/dev/null
    for dir in /sys/class/lcd/*; do
        [ -d "$dir" ] || continue
        echo "--- $dir ---"
        for f in lcd_type window_type octa_id cell_id panel_name resolution display_mode brightness; do
            if [ -r "$dir/$f" ]; then
                printf '%s: %s\n' "$f" "$(cat "$dir/$f" 2>/dev/null | tr '\n' ' ')"
            fi
        done
    done

    echo "=== /sys/class/backlight ==="
    for dir in /sys/class/backlight/*; do
        [ -d "$dir" ] || continue
        echo "--- $dir ---"
        for f in brightness max_brightness actual_brightness bl_power; do
            [ -r "$dir/$f" ] && printf '%s: %s\n' "$f" "$(cat "$dir/$f" 2>/dev/null)"
        done
    done
} > "$OUT_DIR/sysfs/display.txt" 2>&1

log "Collecting input devices & hinge/hall sensor metadata..."
cat /proc/bus/input/devices > "$OUT_DIR/input/bus_input_devices.txt" 2>&1
{
    for ev in /sys/class/input/event*; do
        [ -d "$ev" ] || continue
        name="$(cat "$ev/device/name" 2>/dev/null || echo unknown)"
        sw="$(cat "$ev/device/capabilities/sw" 2>/dev/null || echo none)"
        key="$(cat "$ev/device/capabilities/key" 2>/dev/null || echo none)"
        printf '%s | name=%s | sw=%s | key=%s\n' "$(basename "$ev")" "$name" "$sw" "$key"
    done
} > "$OUT_DIR/input/event_summary.txt" 2>&1

{
    echo "=== /sys/class/sec (if present) ==="
    ls -la /sys/class/sec/ 2>/dev/null
    for d in /sys/class/sec/*hall* /sys/class/sec/*flip* /sys/class/sec/*fold* /sys/class/sec/*tsp* /sys/class/sec/*sub*; do
        [ -e "$d" ] || continue
        echo "--- $d ---"
        ls -la "$d" 2>/dev/null
    done
} > "$OUT_DIR/sysfs/sec_sensors.txt" 2>&1

log "Collecting dmesg and filtered hardware logs..."
dmesg > "$OUT_DIR/logs/dmesg_full.txt" 2>&1
grep -iE 'dsi|sde|mdss|panel|s6e|lcd|ub_con|hall|flip|hinge|fold|lid|gpio_keys|touch|sec_ts|stm|pm8350|regulator' \
    "$OUT_DIR/logs/dmesg_full.txt" > "$OUT_DIR/logs/dmesg_filtered.txt" 2>&1 || true

log "Collecting firmware file listings (filenames only)..."
{
    for fwdir in /vendor/firmware /vendor/firmware_mnt/image /odm/firmware; do
        echo "=== $fwdir ==="
        ls -la "$fwdir" 2>/dev/null
    done
} > "$OUT_DIR/firmware/listings.txt" 2>&1

log "Packing archive to $ARCHIVE..."
tar -czf "$ARCHIVE" -C "$(dirname "$OUT_DIR")" "$(basename "$OUT_DIR")"
ls -lh "$ARCHIVE"
log "Done! Pull with: adb pull $ARCHIVE ./dumps/"
