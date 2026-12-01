# USB Cart Mounter hekate compatibility payload

This is a small, opt-in patch to hekate **6.5.5**, pinned to commit
`9593272c54f8dc127a5a25f91e1ac90e1be6205d`. It retains the official boot path for
entries without `usbcart=1`, including normal sysNAND and emuMMC entries.
Atmosphère and `bootloader/sys/emummc.kipm` remain official and unchanged.

Build with `bash bootloader/build_hekate.sh` from the repository root in a
devkitPro MSYS2/WSL shell in a path without spaces. It requires devkitARM, GNU Make
and a host C compiler. The Windows launcher stages a path without spaces automatically.
The normal release launcher installs those dependencies and builds this payload.
The complete modified Hekate and Nyx source is included in
[`hekate/`](hekate/UPSTREAM.md) and is visible to Git. The normal build compiles
this local tree; it does not download Hekate or reapply the reference patch.
Compatibility headers in `compat/` are synchronized into the tree before building.
Nyx includes the version subtitle; official emuMMC is not rebuilt or replaced.
See [LICENSE](LICENSE) for hekate's GPLv2 license.


The outputs are `bootloader/USBCartMounter-hekate-6.5.5.bin` and
`bootloader/USBCartMounter-nyx.bin` (installed as `bootloader/sys/nyx.bin`). Releases place it at
`SD-Files/bootloader/payloads/USBCartMounter-hekate-6.5.5.bin`. Launch it from the
official hekate Payloads menu and keep the official hekate 6.5.5 / Nyx 1.9.5
support files installed. Launch stock Hekate separately when wanted; this custom
build retains its own update and reboot payloads.
The compatibility payload identifies as 6.5.5 revision 5 (ASCII `5`, byte `0x35`). After its first launch,
hekate's standard update behavior can replace older `bootloader/update.bin` and
`atmosphere/reboot_payload.bin` bootloader payloads, retaining compatibility after
reboot. These are bootloader updates; the official emuMMC module is retained.
Revision 5 matches the FS payload with connection recovery; regenerate your personal FS KIP with the matching delta.
Revision 4 corrected version ordering against the official release (ASCII `1`,
byte `0x31`), so its updater cannot replace this build with stock 6.5.5. The
release also supplies `atmosphere/reboot_payload.bin` explicitly. When explicitly launched, this build retains its own update and reboot payloads,
including over newer stock versions. Launch stock Hekate separately when wanted.
Revision 3 fixes the `usbcart=1` config handler success return and displays
"USB Cart Mounter" in the text menu. Nyx keeps the native Hekate version in
the top-left tab, with "USB Cart Mounter" as a smaller subtitle beneath it. The supplied
`bootloader/sys/nyx.bin` shows that label only for this matching loader revision;
stock hekate keeps its normal version label without the subtitle. Install both files to identify the
loader that is actually running.
Revision 2 fixes the distributed payload's compressed-section ordering. The loader
link script rejects missing payload sections, and `tests/validate_loader.py`
checks that the actual binary reconstructs the linked uncompressed image exactly.
The SD package also includes `bootloader/update.bin`, so an older broken update
payload can be replaced directly from a PC before launching hekate.
The release includes its GPL license and a complete corresponding source archive,
`USBCartMounter-hekate-6.5.5-source.tar.gz`.

For an opted-in entry, hekate fingerprints the FS from the selected NAND **before**
merging the generated KIP. Unsupported firmware or the FAT32-only FS variant
keeps that NAND's original FS and continues its normal boot path. It records an
unsupported-firmware status for the overlay and sysmodule. It never changes the
selected NAND to make USB Cart Mounter work. A corrupt or mismatched KIP/module
stops booting rather than bypassing verification.

For supported 23.5.0 exFAT, the generated KIP reserves `0x56000` bytes for the
official emuMMC module after USB Cart Mounter's `0x10000`-byte prefix. Hekate checks
the module's full SHA-256, copies its code and capabilities without modification,
and connects a startup bridge placed in the original FS text-alignment padding.
The bridge temporarily marks the USB Cart Mounter prefix read-only, so official
emuMMC's `QueryMemory(_start)` obtains its correct base. After official emuMMC
sets up its NAND hooks, the bridge restores the USB Cart Mounter prefix's execute
permission and resumes its normal startup. Permission failures stop the process.

`compat/layout.json`, `compat/usbcart_layout.h`, and the bundled FS delta must
describe the same build. Old generated KIPs must be regenerated with the matching
patcher. The new layout still requires real Switch boot and sleep/wake validation;
compilation and bridge emulation do not establish hardware compatibility.

## Tests and developer exports

`tests/test_compat.c` exercises the actual loader helper with synthetic fixtures,
including fallback, corrupt inputs, byte-identical module copying and branch
targets. It contains no Nintendo code:

```sh
gcc -std=c11 bootloader/tests/test_compat.c -o test_compat
./test_compat
```

Normal compilation requires no FS dump and generates no FS KIP. When developing
a new delta, `compat/export_release.py` accepts a developer's own matching
original FS and the official emuMMC module. It exports only a delta, metadata and
headers; the full FS stays in memory:

```sh
python bootloader/compat/export_release.py --fs /private/FS_exfat.kip1 \
  --emummc /sd/bootloader/sys/emummc.kipm --out build/compat-export
```

Review and test those outputs before replacing the checked-in release inputs.
The user-facing patcher remains responsible for generating each user's KIP.
