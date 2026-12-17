#!/bin/sh
# Load archflip Wi-Fi (QCA6490), Battery (MAX77705), and Audio (ADSP + CS35L41) modules
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
MOD_DIR="$(cd "$SCRIPT_DIR/../../kernel/modules" && pwd)"
FW_DIR="/usr/lib/firmware/qcom/sm8350/samsung/b2q"

# Avoid 60s userspace firmware fallback delay on optional ath11k firmware-2.bin
echo 1 > /sys/class/firmware/timeout 2>/dev/null || true

# Copy read-only Samsung-signed ADSP firmware + PD mapper JSONs from apnhlos/modem if missing
if [ ! -f "$FW_DIR/adsp.mdt" ] || [ ! -f "$FW_DIR/adspr.jsn" ]; then
	mkdir -p /mnt/fw "$FW_DIR"
	for pname in apnhlos modem; do
		DEV=""
		for u in /sys/class/block/*/uevent; do
			if grep -q "^PARTNAME=$pname$" "$u" 2>/dev/null; then
				DEV="/dev/$(basename "$(dirname "$u")")"
				break
			fi
		done
		if [ -n "$DEV" ] && mount -o ro "$DEV" /mnt/fw 2>/dev/null; then
			cp /mnt/fw/image/adsp.* /mnt/fw/image/*.jsn "$FW_DIR/" 2>/dev/null || true
			umount /mnt/fw
		fi
	done
fi

for m in \
	nvmem_qfprom \
	qcom_tsens \
	lmh \
	max17042_battery \
	ath11k \
	ath11k_pci \
	qcom_q6v5_pas \
	cs_dsp \
	snd-soc-wm-adsp \
	snd-soc-cs35l41-lib \
	snd-soc-cs35l41 \
	snd-soc-cs35l41-i2c \
	snd-q6dsp-common \
	q6core \
	q6afe \
	q6afe-clocks \
	q6afe-dai \
	q6adm \
	q6routing \
	q6asm \
	q6asm-dai \
	soundwire-bus \
	snd-soc-qcom-common \
	snd-soc-qcom-sdw \
	snd-soc-sm8250; do
	if [ -f "$MOD_DIR/$m.ko" ]; then
		insmod "$MOD_DIR/$m.ko" 2>&1 | grep -v "File exists" || true
	fi
done

echo "=== BATTERY ==="
for p in /sys/class/power_supply/*; do
	[ -e "$p" ] && echo "$p: status=$(cat "$p/status" 2>/dev/null || echo ?) cap=$(cat "$p/capacity" 2>/dev/null || echo ?)% uV=$(cat "$p/voltage_now" 2>/dev/null || echo ?) uA=$(cat "$p/current_now" 2>/dev/null || echo ?)"
done

echo "=== THERMAL ==="
for z in /sys/class/thermal/thermal_zone*; do
	[ -e "$z" ] && echo "$(cat "$z/type" 2>/dev/null): $(( $(cat "$z/temp" 2>/dev/null || echo 0) / 1000 ))C"
done | head -n 8

echo "=== NETWORK ==="
ip -br link

echo "=== AUDIO ==="
cat /proc/asound/cards 2>/dev/null || echo "no sound cards yet"
