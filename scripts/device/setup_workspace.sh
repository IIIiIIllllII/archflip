#!/bin/sh
# One-command archflip remote agentic coding + Plasma + Cover Workspace installer
set -eu

REPO_DIR="$(cd "$(dirname "$0")/../.." && pwd)"

echo "[1/5] Installing openssh, tmux, tailscale, and Plasma tray/audio packages..."
pacman -S --needed --noconfirm \
	openssh tmux tailscale foot \
	plasma-nm plasma-pa powerdevil \
	pipewire pipewire-alsa pipewire-pulse wireplumber alsa-utils

echo "[2/5] Installing ALSA UCM2, WirePlumber, and systemd services..."
cp -a "$REPO_DIR/rootfs/usr/share/alsa/ucm2/"* /usr/share/alsa/ucm2/
mkdir -p /etc/wireplumber/wireplumber.conf.d
cp "$REPO_DIR/rootfs/etc/wireplumber/wireplumber.conf.d/50-archflip-alsa.conf" \
	/etc/wireplumber/wireplumber.conf.d/

install -m 755 "$REPO_DIR/rootfs/usr/local/bin/archflip-cover-dash" /usr/local/bin/
install -m 755 "$REPO_DIR/rootfs/usr/local/bin/archflip-hinge-plasma" /usr/local/bin/

install -m 644 "$REPO_DIR/rootfs/etc/systemd/system/archflip-hw.service" /etc/systemd/system/
install -m 644 "$REPO_DIR/rootfs/etc/systemd/system/archflip-pd-mapper.service" /etc/systemd/system/
install -m 644 "$REPO_DIR/rootfs/etc/systemd/system/archflip-cover-dash.service" /etc/systemd/system/
install -m 644 "$REPO_DIR/rootfs/etc/systemd/system/archflip-hinge-plasma.service" /etc/systemd/system/

install -m 644 "$REPO_DIR/rootfs/etc/systemd/logind.conf.d/10-archflip-lid.conf" /etc/systemd/logind.conf.d/
mkdir -p /home/alarm/.config
cat > /home/alarm/.config/powerdevilrc <<'EOP'
[AC][SuspendAndShutdown]
LidAction=0

[Battery][SuspendAndShutdown]
LidAction=0

[LowBattery][SuspendAndShutdown]
LidAction=0
EOP
chown alarm:alarm /home/alarm/.config/powerdevilrc
cat > /home/alarm/.config/kscreenlockerrc <<'EOL'
[Daemon]
Autolock=false
LockOnResume=false
EOL
chown alarm:alarm /home/alarm/.config/kscreenlockerrc

# Ensure archflip-hw.service points to the actual repo path
sed -i "s|/root/archflip|$REPO_DIR|g" /etc/systemd/system/archflip-hw.service

echo "[3/5] Enabling boot services..."
systemctl daemon-reload
systemctl disable --now archflip-hinge-tty.service 2>/dev/null || true
systemctl disable --now getty@tty2.service 2>/dev/null || true
systemctl enable archflip-hw.service archflip-pd-mapper.service sddm.service
systemctl enable --now sshd.service tailscaled.service NetworkManager.service
systemctl enable --now archflip-cover-dash.service archflip-hinge-plasma.service

echo "[4/5] Applying speaker volume and saving ALSA state..."
amixer -c 0 cset name='PRI_MI2S_RX Audio Mixer MultiMedia1' 1 >/dev/null 2>&1 || true
amixer -c 0 cset name='Top Digital PCM Volume' 817 >/dev/null 2>&1 || true
amixer -c 0 cset name='Bottom Digital PCM Volume' 817 >/dev/null 2>&1 || true
amixer -c 0 cset name='Top Analog PCM Volume' 16 >/dev/null 2>&1 || true
amixer -c 0 cset name='Bottom Analog PCM Volume' 16 >/dev/null 2>&1 || true
alsactl store 2>/dev/null || true

echo "[5/5] Done! Now run: tailscale up --ssh"
echo "Then from your laptop: ssh alarm@archflip"
