USB Cart Mounter - FS Patcher

Compatibility build: regenerate your FS KIP with this patcher. For emuMMC and firmware
fallback, launch the included USBCartMounter-hekate-6.5.5.bin from hekate Payloads.
Keep the official hekate 6.5.5 support files and unchanged emummc.kipm installed.
The new startup layout still needs validation on a real Switch.

Windows 10/11 (.NET Framework 4.5 or newer). No Python or devkitPro needed by users.
Linux x86_64: use USBCartMounter-Patcher-x86_64.AppImage. It bundles .NET.
Requires a desktop with glibc 2.28+, X11/XWayland and standard GUI libraries.
Extract the release and keep SD-Files beside the AppImage. Make it executable:
  chmod +x USBCartMounter-Patcher-x86_64.AppImage
Then double-click it, or run it from a terminal. If FUSE is unavailable:
  ./USBCartMounter-Patcher-x86_64.AppImage --appimage-extract-and-run
Both versions check for matching dumps beside the application on startup.

Dumping FS with hekate
Boot hekate, open Tools, select the bottom tab ending in Pkg1/2, then tap
Dump Package1/2. Wait for successful extraction, power off, and read the SD on a PC.
Choose ONE file in the patcher:
  SD:/backup/<console-id>/pkg/main/pkg2/ini/FS_exfat.kip1
  SD:/backup/<console-id>/pkg/main/pkg2/ini1.bin
Older hekate uses SD:/backup/<console-id>/pkg2/ini1.bin, with KIPs in pkg2/ini/.
<console-id> is the ID folder under backup; SD: is your SD card's drive letter.
The dump tool reads system eMMC; use a dump matching the supported firmware.
Current hekate distinguishes FS_exfat.kip1 (exFAT) from FS.kip1 (FAT32 only).
The same instructions and copyable paths are displayed in the patcher window.

Upstream references:
https://github.com/CTCaer/hekate/blob/master/nyx/nyx_gui/frontend/gui_tools.c
https://github.com/CTCaer/hekate/releases

1. Extract the release ZIP to a folder. Keep SD-Files beside the patcher EXE.
2. Run USBCartMounter-Patcher.exe.
   It automatically scans beside itself for .kip, .kip1 and .kips files and selects
   a dump only when its contents match the supported FS. Patched/wrong dumps are
   skipped. Rescan checks again after adding a file; Browse is always available.
3. Select your own original FS.kip, FS.kip1, or hekate pkg2/ini1.bin dump.
   This release requires the matching 23.5.0 or 23.6.0 exFAT FS. Compressed and plain KIPs
   are supported. Package2, encrypted content, other firmware, and already patched
   dumps are not accepted. No keys are requested or bundled.
4. Choose FS KIP only or Complete SD release, then Generate and choose a save path.
5. For a complete ZIP, extract your generated ZIP to the SD card root.
   For KIP only, copy the contents of SD-Files to the SD root and copy your generated fs.kip
   to atmosphere/kips/usbcart/fs.kip. Boot the USB Cart Mounter entry in hekate.

The original dump is never modified or uploaded. The output is SHA-256 checked
against the private reference release. Unsupported inputs produce no output.
The public package contains a delta patch and project SD files, not a full FS KIP.
Keep your original dump and generated KIP/personal ZIP private.

Full release build (PowerShell from the repository root):
  .\patcher\Compile-Release.ps1
Or double-click Compile-Release-Windows.bat at the project root. It checks dependencies,
installs missing tools and runs the compile command through PowerShell.
  Compile-Release-Windows.bat -CheckOnly -NoPause   check without changing/installing anything
  Compile-Release-Windows.bat -SetupOnly           install missing tools, then stop
  Compile-Release-Windows.bat -PackageOnly          reuse existing Switch component binaries
  Compile-Release-Windows.bat -SkipLinux            build Windows only
Use -NoPause to avoid the final Enter prompt when launching from a terminal.
Setup uses the official devkitPro base archive/package repositories and Microsoft's
.NET release metadata. A missing .NET SDK is installed locally in patcher/.build-tools.
Pacman synchronizes/updates packages only when required packages are missing.
Protected system installations may require running the launcher as administrator.
Rebuild applications/SD files using existing Switch component binaries:
  .\patcher\Compile-Release.ps1 -PackageOnly
Both commands output the EXE, AppImage, SD-Files folder and public ZIP in release/.
Use -SkipLinux for Windows only. Full builds need devkitPro MSYS2,
devkitA64, libnx and Switch portlibs. Linux packaging needs .NET SDK 10.
Full compilation automatically copies component sources to a temporary workspace
without spaces, then copies successful binaries back. This supports repository
paths such as USB Cart Mounter, which upstream Makefiles cannot build in directly.
Use -SwitchBuildDirectory with a path without spaces to override the workspace parent.
The workspace location is printed and retained for diagnosing errors.

Windows patcher-only build using the bundled delta and current SD-Files folder:
  .\patcher\Build.ps1

Release compilation requires no FS dump or reference ZIP. It embeds the existing
patcher/patches/release.ucpatch and verifies its checksum against release.json.
It never builds the FS payload or reconstructs a KIP, even during validation.
Only the running patcher generates a KIP from a user's original dump.
The public artifact is release/USBCartMounter-Patcher.zip.
The build validates the delta instruction ranges and checks SD-Files excludes KIPs.
Complete SD release reads only the SD-Files folder beside the EXE, including its
subfolders. It does not read SD-files.zip. KIP-only output needs no SD-Files folder.
The maintainer build also uses release/SD-Files, or -SdFilesDirectory for another folder.
For a new supported release, supply an updated delta and matching checksum manifest.

Linux GUI: Avalonia (MIT), https://github.com/AvaloniaUI/Avalonia
Bundled runtime: .NET (MIT), https://github.com/dotnet/runtime
AppImage runtime: https://github.com/AppImage/type2-runtime
SquashFS packaging tools (build time only): https://github.com/plougher/squashfs-tools

Select the firmware version in the patcher before generating your KIP. The original
dump must match that selection and the NAND you will boot. Firmware 23.6.0 emuMMC
uses the included bootloader/sys/usbcart-emummc-2360.kipm with the matching custom
Hekate 6.5.5 payload. Keep the official emummc.kipm for 23.5.0.

Full builds also compile the bundled bootloader/emummc source with devkitA64, libnx
and Python 3. No firmware dumps or console keys are needed to build the release.
