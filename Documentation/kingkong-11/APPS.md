# Cubot KingKong 11 (`kingkong-11`) · Baseline Desktop Apps (#80)

- **Target:** Cubot KingKong 11 (`KINGKONG_11`), kernel `7.3.8-gbaaaa3604772`, Debian arm64 (`forky`), `deck` `0.59.0-1omnipha8` + `keel` `0.59.0-1omnipha7` (`WLR_RENDERER=gles2` on PowerVR BXM-8-256) + `rudder` `0.59.0-1omnipha7`
- **Measured:** `2026-12-16 20:55 CET` (live session on `wayland-0`, `deck.service` `active (running)`, `NRestarts=0`)
- **Disk footprint:** `161 MB` archives downloaded, `668 MB` installed (`6` upgraded, `223` newly installed, `0` removed, `67` held — no `dist-upgrade`); `/` (`PARTLABEL=linux`, `/dev/sdc66`) `28G` used / `167G` free (`15%`).

## Installed Package Set (Debian `forky/main`)

| Package | Version | Arch | `.desktop` ID | Grid Label | FormFactor |
|---|---|---|---|---|---|
| `gnome-console` | `51.0-2` | `arm64` | `org.gnome.Console.desktop` | Console | `Workstation;Mobile;` |
| `gnome-text-editor` | `51.0-1` | `arm64` | `org.gnome.TextEditor.desktop` | Text Editor | `Workstation;Mobile;` |
| `gnome-calculator` | `1:51.1-1` | `arm64` | `org.gnome.Calculator.desktop` | Calculator | `Workstation;Mobile;` |
| `gnome-clocks` | `51.0-1` | `arm64` | `org.gnome.clocks.desktop` | Clocks | `Workstation;Mobile;` |
| `gnome-calendar` | `51.0-1+b1` | `arm64` | `org.gnome.Calendar.desktop` | Calendar | `Workstation;Mobile;` |
| `gnome-contacts` | `51.0-1+b1` | `arm64` | `org.gnome.Contacts.desktop` | Contacts | `Workstation;Mobile;` |
| `gnome-weather` | `50.0-3` | `all` | `org.gnome.Weather.desktop` | Weather | `Workstation;Mobile;` |
| `nautilus` | `51.0.1-3` | `arm64` | `org.gnome.Nautilus.desktop` | Files | `Workstation;Mobile;` |
| `gnome-snapshot` | `51.0-2` | `arm64` | `org.gnome.Snapshot.desktop` | Camera | `Workstation;Mobile;` |
| `loupe` | `51.2-1` | `arm64` | `org.gnome.Loupe.desktop` | Image Viewer | `Workstation;Mobile;` |
| `librsvg2-common` | `2.63.4+dfsg-4` | `arm64` | *(SVG pixbuf loader)* | — | — |

Already present in rootfs (`NoDisplay=true`, hidden from app grid): `mobi.phosh.Shell.desktop` (`deck`), `mobi.phosh.Phoc.desktop` (`keel`), `sm.puri.OSK0.desktop` (`rudder`), `org.freedesktop.Xwayland.desktop`, `python3.14.desktop`.

## Installation & Persistence

Installed directly from Debian `forky/main` without `dist-upgrade`:

```sh
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  gnome-console gnome-text-editor gnome-calculator gnome-clocks \
  gnome-calendar gnome-contacts gnome-weather nautilus \
  gnome-snapshot loupe librsvg2-common
```

- **Persistence:** `Documentation/kingkong-11/kingkong-11-rootfs-sync` (`/usr/local/sbin/kingkong-11-rootfs-sync`) reconciles `/etc/` runtime units/config and `/usr/local/sbin/` helpers only; it does not track or prune `apt`/`dpkg` packages. Because `/` is a persistent `ext4` filesystem on `PARTLABEL=linux` (`/dev/sdc66`), installed packages, `/var/lib/dpkg`, and `/usr/share/applications/*.desktop` persist across reboots on UFS. *(Post-reboot confirmation intentionally deferred — no reboot in `#80` bring-up.)*
- **Flatpak follow-up (not installed):** `flatpak` and Flathub are not installed in this baseline (`apt` Debian packages only). Optional follow-up for third-party mobile apps (e.g. from Flathub aarch64): `sudo apt-get install -y flatpak && flatpak remote-add --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo`.

## Launching Apps

- **From Deck UI:** Tap any icon in the Deck app grid (`Show Only Mobile Friendly Apps` includes all 10 installed apps). `systemd --user` (`systemctl --user show-environment`) already carries `WAYLAND_DISPLAY=wayland-0`, `XDG_RUNTIME_DIR=/run/user/1000`, `DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus`, `PVR_DDK_ROOT=/opt/pvr-ddk-1.15`, `LD_LIBRARY_PATH=/opt/pvr-ddk-1.15/shim/glibc-gl:/opt/pvr-ddk-1.15/shim:/opt/pvr-ddk-1.15/lib64`, and `VK_ICD_FILENAMES=/opt/pvr-ddk-1.15/shim/pvr_ddk115_icd.json`.
- **From CLI / SSH into the live session:**

```sh
WAYLAND_DISPLAY=wayland-0 \
XDG_RUNTIME_DIR=/run/user/1000 \
DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus \
PVR_DDK_ROOT=/opt/pvr-ddk-1.15 \
LD_LIBRARY_PATH=/opt/pvr-ddk-1.15/shim/glibc-gl:/opt/pvr-ddk-1.15/shim:/opt/pvr-ddk-1.15/lib64 \
VK_ICD_FILENAMES=/opt/pvr-ddk-1.15/shim/pvr_ddk115_icd.json \
kgx
```

## Live Verification (`2026-12-16`)

1. **App grid & `Gio.AppInfo`:** `Gio.AppInfo.get_all().filter(a => a.should_show())` returned `TOTAL_SHOULD_SHOW=10` matching the 10 installed `.desktop` entries. `grim -o DSI-1` live capture showed Contacts in the favorites bar and all 9 other icons (`Calculator`, `Calendar`, `Camera`, `Clocks`, `Console`, `Files`, `Image Viewer`, `Text Editor`, `Weather`) rendered in the Deck grid (`deck.service` `active (running)`, `MainPID=663`/`791`, `NRestarts=0`).
2. **Per-app live Wayland launch (`WAYLAND_DEBUG=1`, `GSK_DEBUG=renderer`):** All `10/10` apps stayed alive (`alive=1`), received `xdg_toplevel.configure` and committed `wl_surface.commit()` (`mapped=1`), and ran with `0` crashes:
   - `gnome-console` (`kgx`): `alive=1`, `mapped=1`, `GskVulkanRenderer`
   - `gnome-text-editor`: `alive=1`, `mapped=1`, `GskVulkanRenderer`
   - `gnome-calculator`: `alive=1`, `mapped=1`, `GskVulkanRenderer`
   - `gnome-clocks`: `alive=1`, `mapped=1`, `GskVulkanRenderer`
   - `gnome-calendar`: `alive=1`, `mapped=1`, `GskVulkanRenderer`
   - `gnome-contacts`: `alive=1`, `mapped=1`, `GskVulkanRenderer`
   - `gnome-weather`: `alive=1`, `mapped=1`, `GskVulkanRenderer`
   - `nautilus`: `alive=1`, `mapped=1`, `GskVulkanRenderer`
   - `gnome-snapshot` (`snapshot`): `alive=1`, `mapped=1`, `GskVulkanRenderer`
   - `loupe`: `alive=1`, `mapped=1`, `GskVulkanRenderer`
3. **Renderer & output notes:**
   - **GPU path:** GTK 4.24 (`libgtk-4-1 4.24.1+ds-1`) probes EGL/GLES first (`Not using GL: No EGL configuration available` with `gralloc.rogue.so` `buffer_mtk_init` non-fatal `alog` stderr messages) and selects `GskVulkanRenderer`, loading `/opt/pvr-ddk-1.15/shim/libvulkan_pvr_ddk115.so` + `vulkan.mtk.so` on PowerVR BXM-8-256 (`Driver Status: OK`, `Firmware Status: OK`, `HWR Event Count: 0`). `GSK_RENDERER=cairo` also works as a software fallback.
   - **Non-fatal warnings:** `org.a11y.Bus` (`at-spi2-core` not installed); `gnome-calculator` missing offline currency cache; `nautilus` `org.gnome.Mutter.ServiceChannel` absent on `keel`.
   - **`SPI-1` vs `DSI-1` CLI placement:** `wayland-info` exposes `SPI-1` (`360×360`) before `DSI-1` (`1080×2400`); CLI launches without recent front-touch focus can initially map onto `SPI-1`, whereas Deck grid launches on `DSI-1` target `DSI-1`.
