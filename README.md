# USB Cart Mounter

USBCart lets your Switch mount and play backups straight off an exFat USB drive as if they were a
cartridge — nothing in the card slot, and without modifying Atmosphère itself.
Put an NSP, XCI, NSZ or XCZ on an exFAT drive, pick it in the overlay, and it
shows up on the HOME menu like a real game card.

It grew out of an earlier project which also mounted backups from
USB, but it relied on Atmosphère tweaks. USBCart instead loads a lightly patched
FS module at boot, so the rest of the system stays stock.

This was a personal project for my own console. It's built for firmware **23.5.0
(exFAT) on sysNAND**, booting through hekate. Other firmwares need porting. — see [PORTING.md](PORTING.md).

## Requirements

- A Switch running Atmosphère 23.5.0, booted via hekate.
- A USB drive formatted as exFAT.
- The console's `prod.keys` (you must dump this file yourself) at `sd:/prod.keys`. USBCart
  will not mount any image without a valid key file. `prod.keys` is specific to your
  console and must not be shared.

## Features

- Supports NSP, XCI, NSZ and XCZ images. NSP and XCI load fastest; NSZ and XCZ are
  decompressed on demand, and can be converted to NSP/XCI with USBCart Manager where
  performance matters.
- Requires no cartridge; a mounted image appears on the HOME menu.
- Supports installed updates and DLC.
- Folder browsing in the overlay: directories on the drive are shown as entries
  (A to open, B to go back).
- One entry per title. When the same game is present in multiple formats, the
  preferred format is shown, in the order XCI, NSP, XCZ, NSZ.
- Ejects the active image when the console enters sleep, and prevents sleep while an
  image is mounted (pressing power will still put the console into sleep).
- Caches the game list between sessions, rescanning only after a reboot to prevent load times
  from scanning the drive.
- Optional auto-mount of a chosen image at boot by pressing Y.

## Components

- **Patched FS** (`fs.kip`) — presents the virtual cartridge to the console. Loaded at
  boot by hekate via `kip1=`.
- **cm_usb** — the sysmodule that manages the USB drive and constructs the virtual
  card. It is shared with CartMount v1, which continues to function.
- **Overlay** — the Ultrahand overlay used to browse and mount images.
- **USBCart Manager** — a homebrew application for converting NSZ/XCZ to NSP/XCI and
  for installing updates and DLC.

## Building

The project builds under WSL (Ubuntu) or a devkitPro MSYS2 shell, and requires
devkitA64, libnx, the Switch portlibs and `switch-libzstd`. From the project root:

```bash
bash release/build_release.sh
```

This compiles all components and produces `release/USBCart-<date>.zip`. Copy the
archive's contents to the SD card and boot the **"USBCart - SYS"** entry in hekate with
the cartridge slot empty. On-console notes are included in the archive as
`README-SD.txt`.

## Porting to other firmware

FS is recompiled with every system update, so the patched FS must be regenerated for
each firmware version. [PORTING.md](PORTING.md) documents the process, and `port.bat`
automates the mechanical steps — extracting FS from a dump, fingerprinting it, building
and packaging. Locating the patch sites in a new FS remains a manual task.

## Keys and console dumps

`prod.keys` and the FS dump (`build/fs.kip`) are unique to your console and contain
Nintendo code. They remain on your machine and are excluded from version control, as is
the compiled `.kip`. Do not distribute them.

## Credits

USBCart builds on the work of many homebrew projects:

- **Atmosphère** (Atmosphere-NX; SciresM and contributors) — the custom firmware
  USBCart runs on. Its `gc_types.hpp` game-card definitions and `emummc` KIP/FS-injection
  design were used as references.
- **hekate** (CTCaer) — loads the patched FS at boot via `kip1=`.
- **devkitPro** (WinterMute and the devkitPro team) — the devkitA64 toolchain, libnx and
  the Switch portlibs.
- **libusbhsfs** (DarkMatterCore / Pablo Curiel) — the USB mass-storage filesystem driver
  used by cm_usb, pinned to a specific commit with a local patch
  (`sysmodule/libusbhsfs-cartmount.patch`).
- **Ultrahand Overlay / libultrahand** (ppkantorski) and **libtesla** (WerWolv) — the
  overlay UI framework.
- **Zstandard** (Meta) — NSZ/XCZ decompression, via `switch-libzstd`.
- **nsz** (nicoboss) — the NSZ/NCZ container format and reference decompressor.
- **hactool** (SciresM) — reference for the key-derivation method used to validate
  `prod.keys`.
- **CartMount** — USBCart's predecessor; USBCart reuses its cm_usb base and NSP
  conversion tool (now USBCart Manager).

Each bundled dependency retains its upstream license; see the `LICENSE` and license files
under `overlay/lib/` and `fs_hook/licenses/`.
