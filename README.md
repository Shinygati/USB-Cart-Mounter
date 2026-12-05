# USB Cart Mounter

USB Cart Mounter lets your Switch mount and play backups from a supported USB drive or MicroSD card
as if they were a cartridge, with nothing in the card slot and without modifying
Atmosphère itself. Put an NSP, XCI, NSZ or XCZ on a supported USB drive or in `sd:/games`, select it in the
overlay, and it appears on the HOME menu like a real game card.

It grew out of an earlier project that mounted backups from USB and relied on
Atmosphère tweaks. USB Cart Mounter loads a lightly patched FS module at boot, so
the rest of the system stays stock.

This was a personal project for my own console. It targets **firmware 23.5.0 (exFAT)
on sysNAND**, booting through hekate. Other firmware versions require a matching
port and release delta.

## Requirements

- A Switch on **system firmware 23.5.0 (exFAT)**, running Atmosphère and booted via hekate.
- A USB drive formatted as FAT12/16/32, exFAT, NTFS or EXT2/3/4, or a MicroSD card formatted as FAT32 or exFAT.
- **Your own original FS dump** matching the supported firmware and exFAT variant (an sd card formatted as fat32 still works).
- The **USB Cart Mounter FS Patcher** for Windows or Linux to generate your personal `fs.kip`.
- The console's `prod.keys` (you must dump this file yourself), preferably at `sd:/switch/prod.keys` so other homebrew can use the same file. `sd:/prod.keys` and `sd:/config/usbcart/prod.keys` are also supported.
- USB Cart Mounter will not mount any image without a valid key file.
- `prod.keys` is specific to your console and must not be shared.

## Required FS patching and installation

**Every user must provide their own FS dump and run the patcher.** Public releases
do not include `fs.kip`, an FS dump, or console keys. A source build does not generate
FS either; it builds the patcher applications and the project's SD files.

This release adds FS reconnection after `cm_usb` restarts. Regenerate your personal
FS KIP with the matching patch and copy the matching Hekate/SD files together.
The public update also includes a source PowerShell patcher: run
`./Apply-Patch.ps1 -SourceDump "path/to/FS_exfat.kip1"` from its extracted folder.
It uses the same validated delta format as the GUI and creates a private personal
ZIP containing the generated KIP and the bundled SD files. Configuration is stored
under `sd:/config/usbcart/`; remove old VCM overlays to avoid running an older build.

1. Extract the release ZIP. Keep the `SD-Files` folder beside
   `USBCartMounter-Patcher.exe` or `USBCartMounter-Patcher-x86_64.AppImage`.

2. In hekate, open **Tools**, select the bottom tab ending in **Pkg1/2**, then choose
   **Dump Package1/2**. Wait for successful extraction, power off, and connect the
   SD card to your PC.

3. Use one matching file from your SD card:

   - `backup/<console-id>/pkg/main/pkg2/ini/FS_exfat.kip1`
   - `backup/<console-id>/pkg/main/pkg2/ini1.bin`
   - Older hekate versions may use `backup/<console-id>/pkg2/ini1.bin`.

4. Run the patcher and select the dump with **Browse**. It also scans beside itself
   for matching `.kip`, `.kip1` and `.kips` files; **Rescan** checks again after adding a file.
   Compressed and uncompressed FS KIPs are supported. Wrong firmware, the FAT32-only
   variant, modified dumps and already-patched KIPs are rejected.

5. Choose **FS KIP only** or **Complete SD release**, then click **Generate**.
   For KIP only, copy the contents of `SD-Files` to your SD root and place the generated
   file at `atmosphere/kips/usbcart/fs.kip`. For a complete release, extract your
   generated personal ZIP to the SD root. The complete-release option reads the
   `SD-Files` folder beside the patcher.

6. Keep the official **hekate 6.5.5 / Nyx 1.9.5** support files on the SD card,
   including its unmodified `bootloader/sys/emummc.kipm`. In hekate's **Payloads**
   menu, launch `USBCartMounter-hekate-6.5.5.bin`, then select **USB Cart Mounter - SYS**
   or **USB Cart Mounter - EMU** in **More configs**, with the cartridge slot empty.
   The compatibility payload is included under `SD-Files/bootloader/payloads`.

The compatibility hekate uses `usbcart=1` only in USB Cart Mounter entries. Existing
normal sysNAND and emuMMC entries retain their normal FS loading path. Atmosphère
and the official emuMMC module are unchanged. Normal boot entries disable USB Cart
Mounter's auto-mounting. The compatibility payload uses hekate's normal update
mechanism for older bootloader/reboot payloads to retain compatibility after reboot.
A detected FS other than **23.5.0
exFAT** skips the USB Cart Mounter replacement and continues booting the selected
NAND normally, provided hekate supports that firmware. The overlay displays an
unsupported-FS warning and blocks mounting for that boot. The handoff is recorded
at `sd:/config/usbcart/boot_status.txt`.

This compatibility build passes compilation and startup-bridge emulation checks;
booting and sleep/wake on a real Switch still need validation. Regenerate your
personal `fs.kip` with this release's patcher: the older generated KIP does not
match this compatibility payload. FS dumps and generated KIPs are never bundled.

`<console-id>` is the folder under `backup`. The hekate dump tool reads system eMMC;
the dumped FS must match the firmware and variant you intend to boot. The patcher
shows the dump instructions and paths, checks the input, and verifies the output
SHA-256 before saving. Dumping and patching are local operations.

On Linux, make the AppImage executable before launching it:

```bash
chmod +x USBCartMounter-Patcher-x86_64.AppImage
./USBCartMounter-Patcher-x86_64.AppImage
```

It bundles .NET and targets x86_64 Linux desktops with glibc 2.28+ and X11/XWayland.
If FUSE is unavailable, run:

```bash
./USBCartMounter-Patcher-x86_64.AppImage --appimage-extract-and-run
```

Keep your dump, keys, generated KIP and personal SD ZIP private.

## Features

- USB Cart Mounter Manager opens on **Games**. Select an image from USB or
  `sd:/games` and press **A** to close Manager and mount it. Wait for the game card
  icon on HOME; use the overlay's Status entry if mounting reports an error.
  **L / R** switches between Games, Convert, Updates and DLC. Manager and `cm_usb`
  must come from the same release for mounting from the NRO.
- Manager's **Games** and **Convert** tabs reuse the overlay's game list cache.
  A scan started by either app continues in `cm_usb` after it closes; **Rescan**
  requests a fresh shared list. Updates and DLC use their own package scan.
- On **Convert**, press **ZR** to choose **NSP** or **XCI** output. Inputs can be
  NSP, XCI, NSZ or XCZ; compressed output is not produced. Existing output files
  are preserved. NSP/NSZ to XCI needs `prod.keys`; NSZ to XCI also uses temporary
  space for an unpacked NSP. Successful conversion refreshes the shared list and
  prefers the converted file even when the original is kept. Split originals are
  kept when converting, regardless of the delete-source setting.
- Select **Game source** in the overlay to switch between **USB hard drive** and
  **MicroSD (sd:/games)**. The selection is remembered; switching the browser source
  leaves the currently mounted game inserted.
- MicroSD scans only `sd:/games` and its subfolders. It supports FAT32 and exFAT;
  the console still needs the supported exFAT firmware and matching patched FS.
- Split images are shown as one game and read across part boundaries. Supported
  names include `Game.xc0`, `Game.xc1`, ...; `Game.ns0`, `Game.ns1`, ...; and
  `Game.xci.00`, `Game.xci.01`, ... (also `.nsp`, `.nsz` and `.xcz`, with `.0` or
  `.00` numbering). A folder named `Game.nsp` or `Game.xci` containing `00`, `01`, ...
  is also supported. Keep all parts together, numbered consecutively from zero.
  Missing or empty parts are rejected. On FAT32, each part must be below 4 GiB.
- Supports NSP, XCI, NSZ and XCZ images. NSP and XCI load fastest; NSZ and XCZ are
  decompressed on demand and can be converted to NSP/XCI with USB Cart Mounter
  Manager where performance matters.
- Requires no cartridge; a mounted image appears on the HOME menu.
- Supports installed updates and DLC.
- Folder browsing in the overlay: directories on the drive are shown as entries
  (A to open, B to go back).
- One entry per title. When the same game is present in multiple formats, the
  preferred format is shown, in the order XCI, NSP, XCZ, NSZ.
- Prevents automatic sleep while a USB image is mounted; pressing power still puts
  the console to sleep and ejects the USB image. MicroSD images allow normal sleep
  and stay mounted when the console sleeps.
- Caches the game list between sessions and rescans after a reboot to reduce time
  spent scanning the drive.
- Optional auto-mount of a chosen image at boot by pressing Y.

## Components

- **Patched FS** (`fs.kip`) — presents the virtual cartridge to the console. Loaded at
  boot by hekate via `kip1=`. Generated by the user with the patcher, never bundled.
- **FS Patcher** — Windows EXE and Linux AppImage that apply the release delta to
  the user's matching FS dump and optionally package their personal SD release.
- **cm_usb** — the sysmodule that manages the USB drive and constructs the virtual
  card. It is shared with CartMount v1, which continues to function.
- **Overlay** — the Ultrahand overlay used to browse and mount images.
- **USB Cart Mounter Manager** — a homebrew application for mounting games,
  converting NSZ/XCZ to NSP/XCI and installing updates and DLC.

## Building

The release build runs on **Windows 10/11 x64** and generates both the Windows
patcher and Linux AppImage, plus the sysmodule, overlay and USB Cart Mounter Manager.

Extract the complete source ZIP before building, or use a Git checkout. Keep
`patcher/patches/` and `bootloader/compat/` from that same source snapshot; their
hashes are checked together before compilation. No downloaded submodule folders
or prebuilt Switch binaries need to be copied into a fresh source tree.

Double-click [Compile-Release-Windows.bat](Compile-Release-Windows.bat) at the
project root, or run it from PowerShell:

```powershell
.\Compile-Release-Windows.bat -NoPause
```

The launcher checks dependencies, installs missing tools and calls the PowerShell
release build. It reuses an existing devkitPro installation when available. Missing
devkitPro/MSYS2 can be installed from the official base archive; a missing
.NET SDK 10 is installed locally under `patcher/.build-tools/dotnet` using Microsoft's release
metadata and SHA-512 verification. Pacman installs missing packages and performs its
required synchronized updates. Protected installations may require administrator rights.

Build dependencies are devkitA64, devkitARM, a host C compiler, libnx, Switch tools, `switch-libzstd`, `switch-ntfs-3g`, `switch-lwext4`, curl, zlib/minizip,
mbedTLS, FreeType, HarfBuzz, PNG and bzip2 portlibs; Windows .NET Framework 4.x;
and .NET SDK 10 for Linux packaging. The build fetches the pinned libusbhsfs and
libultrahand sources, applies the included libusbhsfs patch, and downloads the GUI
and AppImage packaging dependencies. Internet access is required to download missing
dependencies.

USB filesystem support uses the GPL build of libusbhsfs and links NTFS-3G and lwext4.
The Switch still requires the supported **23.5.0 exFAT firmware variant**, regardless
of the USB drive format. USB discovery and scans run off the overlay UI thread;
completed lists are cached by cm_usb. Press B to return to Ultrahand while loading;
the scan continues even when you close Ultrahand and return to HOME. Reopen the
overlay to see the completed list. Folder and game names wrap and use the selected
light-blue theme colour.

The complete modified Hekate/Nyx source is included under
[`bootloader/hekate/`](bootloader/hekate/UPSTREAM.md). The release build compiles
that local source tree, including our compatibility changes and menu subtitle.
To build just Hekate and Nyx, run `bash bootloader/build_hekate.sh` in the
devkitPro MSYS2/WSL shell from a path without spaces.

The Switch components build in a temporary workspace without spaces, so the repository
can remain in a folder named `USB Cart Mounter`. Successful component binaries are copied
back. Release packaging uses a separate short temporary staging folder, and final
outputs are written to:

```text
release/
  USBCartMounter-Patcher.exe
  USBCartMounter-Patcher-x86_64.AppImage
  Apply-Patch.ps1
  Core.cs
  patches/
  SD-Files/
  README.txt
  USBCartMounter-hekate-6.5.5-source.tar.gz
  USBCartMounter-Patcher.zip
```

Provide the public ZIP with its patcher applications and `SD-Files` folder. Users
must then supply their own matching FS dump and follow the patching steps above.
Do not include a generated KIP or personal SD ZIP in a public release.

Useful launcher options:

```powershell
.\Compile-Release-Windows.bat -CheckOnly -NoPause  # Check dependencies; install/build nothing
.\Compile-Release-Windows.bat -SetupOnly          # Install missing dependencies only
.\Compile-Release-Windows.bat -PackageOnly        # Reuse existing Switch binaries; rebuild patchers/package
.\Compile-Release-Windows.bat -SkipLinux          # Build the Windows release only
```

Use a full build first after updating the source. `-PackageOnly` requires matching
compiled components, the bundled Hekate version and its corresponding source archive.
If your Windows temporary path contains spaces, choose a build workspace without
spaces explicitly:

```powershell
.\Compile-Release-Windows.bat -SwitchBuildDirectory C:\USBCartBuild -NoPause
```

For direct PowerShell builds when the required tools (including `dotnet` for Linux
packaging) are already on `PATH`:

```powershell
.\patcher\Compile-Release.ps1
```

**Compiling requires no FS dump, reference ZIP or prebuilt FS KIP.** It validates and
embeds the supplied [release delta](patcher/patches/release.ucpatch) and
[checksum manifest](patcher/patches/release.json). Only the running patcher generates
`fs.kip` from a user's dump. This delta is a
required source-release asset; keep it and its manifest when uploading the project.

## Source publication

The project source, build/setup scripts, firmware profiles, patcher code, release
delta and SD templates belong in GitHub. Downloaded dependency source trees are fetched
at pinned commits by the build scripts and are excluded from version control.

[.gitignore](.gitignore) excludes **every `build` folder**, the entire generated `release` folder,
dependency/tool caches, compiled binaries, keys and firmware dumps. The required
[manager/Makefile.nro](manager/Makefile.nro) is explicitly retained despite its extension.
[.gitattributes](.gitattributes) keeps shell scripts in LF format and preserves the
binary delta unchanged.

Use Git when uploading the working tree so these exclusions are honored. Generated
public ZIPs can be attached to GitHub Releases separately.

## Porting to other firmware

FS changes with system updates. Supporting another firmware requires a matching
[firmware profile](fs_hook/firmware/), tested FS hook changes and an updated release
delta/checksum manifest. The normal release build does not regenerate this delta or
compile FS. Editing the low-level hook source alone does not change the bundled patch.

## Keys and console dumps

USB Cart Mounter searches for `prod.keys` in this order:

1. `sd:/prod.keys`
2. `sd:/switch/prod.keys`
3. `sd:/config/usbcart/prod.keys`

Only one copy is needed. The first file found is used; an invalid file there is
reported instead of silently falling back to another copy. If keeping the file
in `sd:/switch/`, remove any obsolete copy from the SD root. Missing or invalid
keys are checked again on each mount attempt, so adding or replacing the file
does not require a reboot.

`prod.keys` is console-specific, and FS dumps contain Nintendo code. Keep both on your
own machine. Original dumps, generated `.kip` / `.kip1` / `.kips` files, firmware `.bin`
files, keys and personal SD ZIPs are excluded from version control. Do not distribute them.

## Credits

USB Cart Mounter builds on the work of many homebrew projects:

- **Atmosphère** (Atmosphere-NX; SciresM and contributors) — the custom firmware
  USB Cart Mounter runs on. Its `gc_types.hpp` game-card definitions and `emummc`
  KIP/FS-injection design were used as references.
- **hekate** (CTCaer) — loads the patched FS at boot via `kip1=`. The opt-in
  [compatibility payload](bootloader/README.md) adds the FS layout integration
  and firmware fallback while retaining the official emuMMC module.
- **devkitPro** (WinterMute and the devkitPro team) — the devkitA64 toolchain, libnx and
  the Switch portlibs.
- **libusbhsfs** (DarkMatterCore / Pablo Curiel) — the USB mass-storage filesystem driver
  used by cm_usb, pinned to a specific commit with a local patch
  ([local patch](sysmodule/libusbhsfs-cartmount.patch)).
- **Ultrahand Overlay / libultrahand** (ppkantorski) and **libtesla** (WerWolv) — the
  overlay UI framework.
- **Zstandard** (Meta) — NSZ/XCZ decompression, via `switch-libzstd`.
- **nsz** (nicoboss) — the NSZ/NCZ container format and reference decompressor.
- **hactool** (SciresM) — reference for the key-derivation method used to validate
  `prod.keys`.
- **CartMount** — USB Cart Mounter's predecessor. USB Cart Mounter reuses its cm_usb
  base and NSP conversion tool, now called USB Cart Mounter Manager.

See [LICENSE](LICENSE) for the project license and [fs_hook/licenses](fs_hook/licenses/)
for included reference licenses. Downloaded dependencies retain the license files
in their pinned upstream source archives; those files are also present in the
temporary build workspace.
