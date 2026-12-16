# Cubot KingKong 11 (`kingkong-11`) · Baseline Desktop Apps (#80)

- **Target:** Cubot KingKong 11 (`KINGKONG_11`), kernel `7.3.8-gbaaaa3604772`, Debian arm64 (`forky`), `deck` `0.59.0-1omnipha8` + `keel` `0.59.0-1omnipha7` (`WLR_RENDERER=gles2` on PowerVR BXM-8-256) + `rudder` `0.59.0-1omnipha7`
- **Measured:** `2026-12-16 20:55 CET` (initial install & live launch) and `2026-12-16 21:20 CET` (post-reboot verification on boot `2993f33f-1ab1-430f-8666-d69368a15c0a`, started `2026-12-16 21:07:20` via `uptime -s`; live session on `wayland-0`, `deck.service` `active (running)`, `MainPID=866`, `NRestarts=0`)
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

- **Persistence:** `Documentation/kingkong-11/kingkong-11-rootfs-sync` (`/usr/local/sbin/kingkong-11-rootfs-sync`) reconciles `/etc/` runtime units/config and `/usr/local/sbin/` helpers only; it does not track or prune `apt`/`dpkg` packages. Because `/` is a persistent `ext4` filesystem on `PARTLABEL=linux` (`/dev/sdc66`), installed packages, `/var/lib/dpkg`, and `/usr/share/applications/*.desktop` persist across reboots on UFS. **Post-reboot confirmed (`2026-12-16 21:20 CET`):** after a clean reboot (`a2752a2f-8d66-42ca-a064-a9f73c33410a`, started `18:15:45` / journal `18:16:02 CET`, ended `21:06:44 CET` → `2993f33f-1ab1-430f-8666-d69368a15c0a`, `uptime -s 2026-12-16 21:07:20` / journal `21:07:44 CET`), `dpkg-query` confirmed all `10` apps plus `librsvg2-common` remain `install ok installed` at the exact versions listed above.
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

Initial live verification (`20:55 CET`, pre-reboot boot `a2752a2f-8d66-42ca-a064-a9f73c33410a`) and post-reboot verification (`21:19–21:21 CET`, boot `2993f33f-1ab1-430f-8666-d69368a15c0a`, `uptime -s 2026-12-16 21:07:20`) both passed for all `10/10` apps:

1. **App grid & `Gio.AppInfo`:** `Gio.AppInfo.get_all().filter(a => a.should_show())` returned `TOTAL_SHOULD_SHOW=10` matching the 10 installed `.desktop` entries both before and after reboot. Post-reboot `grim -o DSI-1` live capture (`21:19`) showed Contacts in the favorites bar and all 9 other icons (`Calculator`, `Calendar`, `Camera`, `Clocks`, `Console`, `Files`, `Image Viewer`, `Text Editor`, `Weather`) rendered in the Deck grid.
2. **Per-app live Wayland launch (`WAYLAND_DEBUG=1`, `GSK_DEBUG=renderer`):** Post-reboot, all `10/10` apps launched sequentially on `wayland-0` stayed alive (`alive=1`), received `xdg_toplevel.configure` (`2` events each) and committed `wl_surface.attach` + `wl_surface.commit()` (`mapped=1`), with `0` crashes, `0` Wayland protocol errors, and `0` fatal GL/renderer errors:
   - `gnome-console` (`kgx`): `alive=1`, `mapped=1`, `GskVulkanRenderer` (`10` commits, `9` attaches)
   - `gnome-text-editor`: `alive=1`, `mapped=1`, `GskVulkanRenderer` (`30` commits, `28` attaches)
   - `gnome-calculator`: `alive=1`, `mapped=1`, `GskVulkanRenderer` (`30` commits, `28` attaches)
   - `gnome-clocks`: `alive=1`, `mapped=1`, `GskVulkanRenderer` (`3` commits, `1` attach)
   - `gnome-calendar`: `alive=1`, `mapped=1`, `GskVulkanRenderer` (`3` commits, `2` attaches)
   - `gnome-contacts`: `alive=1`, `mapped=1`, `GskVulkanRenderer` (`3` commits, `2` attaches)
   - `gnome-weather`: `alive=1`, `mapped=1`, `GskVulkanRenderer` (`3` commits, `1` attach)
   - `nautilus`: `alive=1`, `mapped=1`, `GskVulkanRenderer` (`5` commits, `4` attaches)
   - `gnome-snapshot` (`snapshot`): `alive=1`, `mapped=1`, `GskVulkanRenderer` (`54` commits, `53` attaches)
   - `loupe`: `alive=1`, `mapped=1`, `GskVulkanRenderer` (`3` commits, `1` attach)
   - Post-test session & GPU health: `deck.service` stayed `active (running)` (`MainPID=866`, `NRestarts=0`), and `/proc/pvr/status` reported `Driver Status: OK`, `Firmware Status: OK`, `HWR Event Count: 0` (`Server Errors: 2`, unchanged from pre-test baseline).
3. **Renderer & output notes:**
   - **Deck compositor vs. app renderer:** `keel` (the Deck compositor) runs on PowerVR BXM-8-256 with `WLR_RENDERER=gles2` (`WLR_RENDER_DRM_DEVICE=/dev/dri/renderD128`, `#77`). By contrast, the GTK 4.24 (`libgtk-4-1 4.24.1+ds-1`) client apps probe `Not using Vulkan: no dmabuf support` and EGL/GLES (`Not using GL: No EGL configuration available` with non-fatal `gralloc.rogue.so` `buffer_mtk_init` `alog` stderr messages) and select `GskVulkanRenderer`, rendering via the PowerVR Vulkan ICD (`VK_ICD_FILENAMES=/opt/pvr-ddk-1.15/shim/pvr_ddk115_icd.json`) while `keel` composites their surfaces with GLES2. `GSK_RENDERER=cairo` also works as a software fallback.
   - **Non-fatal warnings:** `org.a11y.Bus` (`at-spi2-core` not installed); `gnome-clocks` GeoClue2 `AccessDenied`; `gnome-calculator` missing offline currency cache; `gnome-weather` Adwaita/Gjs deprecation warnings; `nautilus` `org.gnome.Mutter.ServiceChannel` absent on `keel`; `gnome-snapshot` portal request proxy warning.
   - **`SPI-1` vs `DSI-1` CLI placement:** `wayland-info` exposes `SPI-1` (`360×360`) before `DSI-1` (`1080×2400`); CLI launches without recent front-touch focus initially configure at `360×360` (`SPI-1`), whereas Deck grid launches on `DSI-1` target `DSI-1`.

## Browser (`chromium`, shared profile + CDP)

- **Setup:** Debian `chromium` 156.0.8078.129 plus the shared `deck` console-ui setup (`deck/contrib/console-ui/install-console-ui-browser`): `/usr/local/bin/omnipha-browser`, `/etc/chromium.d/60-omnipha-mobile`, `/etc/chromium/policies/recommended/50-omnipha-mobile.json`, `/usr/local/share/applications/chromium.desktop`, `http/https/html` handlers in `/etc/xdg/mimeapps.list`.
- **Debug mode:** every launch carries `--remote-debugging-port=9222` (loopback only, no `--remote-debugging-address`). Profile `~/.config/chromium` (symlink `~/.config/chromium-omnipha`), shared by user and agent.
- **Agent access:** OpenClaw browser profile `deck` = `{"cdpUrl":"http://127.0.0.1:9222","attachOnly":true}`, `browser.defaultProfile=deck`.
- **Dock:** `gsettings mobi.phosh.shell favorites` has `chromium.desktop` instead of `firefox-esr.desktop` (user dconf; the system schema override dir `/usr/local/share/glib-2.0/schemas` does not exist on this device).
- **Measured (2026-12-16 23:00-23:08 CET):** `omnipha-browser` start: CDP up in 2 s, listener `127.0.0.1:9222`. OpenClaw `browser` tool (`profile=deck`): `tabs`, `navigate` (example.org), `snapshot` OK. `gio launch chromium.desktop` with a running instance: "Opening in existing browser session". Not measured: icon tap on the Deck grid by hand.
- **Known noise:** `pvr-vk-icd` / ZINK `VK_ERROR_INCOMPATIBLE_DRIVER` and `vaInitialize failed` in the Chromium log; browser works regardless.
