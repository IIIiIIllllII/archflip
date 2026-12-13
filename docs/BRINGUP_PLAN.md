# `archflip` Bring-Up Architecture & Roadmap (`samsung-b2q` / SM8350)

## Goal
Native Arch Linux ARM on Samsung Galaxy Z Flip 3 (`samsung-b2q`, Qualcomm SM8350) with hinge-separated physical consoles:
- **Unfold (Main Panel):** `tty1`
- **Fold (Cover Panel):** `tty2`

## Architecture Split
1. **RootFS & Packaging Pipeline (`rootfs/`)**
   - Adapted from `LuCiLuna/oneplus9pro-arch` (SM8350 Arch Linux ARM base, userspace firmware loading, pacman packages, systemd services).
   - Stripped of `lemonadep`-specific kernel patches, DTS, and Fastboot flashing scripts.
2. **Kernel, DTS & Panel Drivers (`kernel/`)**
   - Based on postmarketOS `linux-postmarketos-qcom-sm8350` + `samsung-b2q` bring-up patches.
   - Flashing model: Samsung Download Mode + **Heimdall** + **empty `dtbo` image** (sized strictly to the device's verified `dtbo` partition size).
   - Never touches `efs`, `persist`, `modem`, `param`, or `xbl`.
3. **Dual-Display & Hinge Console Isolation (`packages/archflip-hinge-tty/`)**
   - Kernel exposes two DRM connectors/CRTCs (or two panel outputs) + hinge/hall sensor `evdev` switch event.
   - Userspace `evdev` daemon (or DRM/KMS console switcher — `kmscon` / `fbcon` map binding depending on dual-CRTC vs single-fbcon constraints) binds:
     - Unfolded → Main panel active, `tty1` attached, cover panel blanked/DPMS off
     - Folded → Cover panel active, `tty2` attached, main panel blanked/DPMS off
   - Note on Linux `fbcon` vs `kmscon`/DRM-native console: standard kernel `fbcon` attaches all displays to a single `/dev/fb0` emulation layer unless configured carefully or replaced by per-connector `kmscon`/DRM terminal instances (`tty1` on main connector, `tty2` on cover connector) or `con2fbmap` with separate framebuffers. We will lock down the exact mechanism once both DRM connectors are verified in kernel bring-up.

## Phased Bring-Up Plan

### Phase 0 — Ground-Truth Collection & Reference Sync (Current)
- [ ] Clone upstream references into `refs/` (`oneplus9pro-arch`, `pmaports`, `linux-postmarketos-qcom-sm8350`).
- [ ] User reviews and manually runs `scripts/device/collect_b2q_dump.sh` on `samsung-b2q` and pulls `b2q_dump.tar.gz` into `dumps/`.
- [ ] User optionally records one fold/unfold `getevent -lt` trace to confirm exact hinge `evdev` event code/values.
- [ ] Decompile `dumps/b2q_dump/fdt/live.dtb` locally via `dtc -I dtb -O dts` to extract exact hardware truth (regulators, GPIOs, DSI0/DSI1 panel nodes, MIPI init sequences, hall/hinge GPIOs).

### Phase 1 — Minimal Mainline Boot (UART/USB RNDIS + Main Panel)
- [ ] Verify `linux-postmarketos-qcom-sm8350` builds cleanly on host (`aarch64` cross-toolchain).
- [ ] Assemble `sm8350-samsung-b2q.dts` (via GPT-6.2 Astra Task Packet with Ground-Truth Context) for boot + USB gadget + main display.
- [ ] Generate manual Heimdall flash script (`empty dtbo` + `boot.img`) for user review/execution.

### Phase 2 — Cover Panel & Hinge Sensor Bring-Up
- [ ] Extract exact cover panel MIPI DSI init sequence, regulators, reset/TE GPIOs, and timings from `live.dtb` + downstream kernel source.
- [ ] Delegate cover `drm_panel` driver & DTS wiring to GPT-6.2 Astra via Task Packet.
- [ ] Verify both DRM connectors (`DSI-1`, `DSI-2` or equivalent) and hinge `evdev` switch (`SW_LID` / hall GPIO) in live Linux.

### Phase 3 — Arch Linux ARM RootFS & Hinge-Separated `tty1` / `tty2`
- [ ] Port `oneplus9pro-arch` rootfs build scripts into `rootfs/` targeting `samsung-b2q`.
- [ ] Delegate `archflip-hinge-tty` (`evdev` + DRM/console binding daemon) to GPT-6.2 Astra via Task Packet.
- [ ] Verify seamless physical console isolation: Unfold → `tty1` (main), Fold → `tty2` (cover).
