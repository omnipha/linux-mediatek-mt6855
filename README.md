<div align="center">

# 🐧 Linux for MediaTek MT6855

**Mainline Linux on the Dimensity 7025. Developed on the phone, for the phone.**

![Kernel](https://img.shields.io/badge/Linux-7.3.8-FCC624?logo=linux&logoColor=black)
![SoC](https://img.shields.io/badge/SoC-Dimensity%207025-F47920?logo=mediatek&logoColor=white)
![Arch](https://img.shields.io/badge/arch-arm64-0091BD?logo=arm&logoColor=white)
![Status](https://img.shields.io/badge/status-experimental-orange)
![Dev](https://img.shields.io/badge/developed%20on-the%20phone-brightgreen)

[📱 Devices](#-devices) · [🧭 What this is](#-what-this-is) · [🤖 On the phone](#-developed-on-the-phone) · [🚀 Try it](#-try-it) · [🤝 Join in](#-join-in)

</div>

---

## 🧭 What this is

A kernel tree that boots real Linux on MediaTek MT6855 phones: **Linux 7.3.8 with Dimensity 7025 support**, one device tree per phone. Upstream Linux has no MT6855 support at all, so the SoC base, pinctrl, clocks and device trees are written here.

The kernel does not lock you into an operating system. **We run Debian on the phones**, with our own interface: [deck](https://github.com/omnipha/deck) (shell), [keel](https://github.com/omnipha/keel) (Wayland compositor) and [rudder](https://github.com/omnipha/rudder) (on-screen keyboard). That is our choice, not a requirement. Boot whatever you like on top of this kernel.

- 🧬 **One kernel per SoC.** MT6855 code lives once in the shared tree. Each phone adds its own device tree and wiring, so most work carries over.
- 🔬 **Honest status.** Every result names the phone, the kernel build and the evidence. Nothing is claimed that was not measured.
- 📦 **Source, not an installer.** You get a buildable kernel and the notes to run it. There is no one-click image yet.

The base is vanilla Linux `v7.3.8` from kernel.org, imported without upstream history and developed forward from here.

## 📱 Devices

| | Device | Model | SoC | Codename | Status |
|---|---|---|---|---|---|
| 🟢 | **Cubot KingKong 11** | KINGKONG 11 | Dimensity 7025 | `kingkong-11` | [KingKong 11 status](Documentation/kingkong-11/STATUS.md) |

Another phone on the same SoC mostly needs a device tree, not a new kernel. Own an MT6855 phone? [Open an issue](https://github.com/omnipha/linux-mediatek-mt6855/issues) and help us test.

## 🤖 Developed on the phone

This tree is **developed directly on the phones**. The KingKong 11 runs Debian from its UFS, builds its own kernel and flashes it to its own boot slot. The phone is dev machine, test bench and target at once. Humans and agents work on it together.

- 🔁 Edit, build, flash, measure, all against the real device
- 🛟 A broken boot returns to the Preloader, where the phone can be reflashed
- 📝 Findings go into issues and the status page as they happen
- ♻️ The phone updates its own kernel with an on-device OTA helper

## 🚀 Try it

```sh
git clone https://github.com/omnipha/linux-mediatek-mt6855.git
cd linux-mediatek-mt6855
./build-kingkong11.sh --authorized-keys ~/.ssh/id_ed25519.pub --root PARTLABEL=linux
```

The script builds the kernel, modules and device tree from `omnipha_mt6855_defconfig` and packs an Android `boot.img` with checksums. Debian root filesystem on UFS and the deck, keel and rudder session: [Rootfs guide](Documentation/kingkong-11/ROOTFS.md).

> ⚠️ **Not an installer.** Flashing boot partitions can brick the phone or erase data. Unlock the bootloader only if you accept that, back up calibration and modem partitions first, and keep a way back to the Preloader and stock.

## 🤝 Join in

The fastest way to help is to use the thing. Install this kernel on your phone, install a coding agent on the phone and clone this repo onto it. When something is missing, fix it right there on the device and send it back. The next person gets it for free.

- 🐛 [Open issues](https://github.com/omnipha/linux-mediatek-mt6855/issues)
- 📋 Report results with exact model, kernel build, config and logs. Strip serials, IMEIs, MACs, IPs and credentials.
- 🔀 Contributions welcome: [organization contribution guide](https://github.com/omnipha/.github/blob/main/CONTRIBUTING.md).

## 📚 Docs

- [KingKong 11 status](Documentation/kingkong-11/STATUS.md) and [full measurements](Documentation/kingkong-11/status-details.md)
- [Debian rootfs and OTA updates](Documentation/kingkong-11/ROOTFS.md)
- [Display bring-up](Documentation/kingkong-11/DISPLAY.md)
- [General Linux kernel README](README)

## 🙏 Credits and license

Built on Linux from [kernel.org](https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git). The MT6855 SoC base and drivers build on [No-22-Github/beryl-mainline-linux](https://github.com/No-22-Github/beryl-mainline-linux), the mainline port for the Redmi Note 14 5G, which uses the same SoC. Authorship, SPDX identifiers and license terms are retained.

Kernel licensing: [COPYING](COPYING).
