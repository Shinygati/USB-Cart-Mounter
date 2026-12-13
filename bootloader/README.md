# USB Cart Mounter Hekate compatibility payload

The included Hekate/Nyx source retains the **6.5.5 / 1.9.5** base at upstream
commit `9593272c54f8dc127a5a25f91e1ac90e1be6205d`, with USB Cart Mounter shown
beneath the Hekate version. The compatibility payload uses revision 6.

USB Cart Mounter supports the **23.5.0 and 23.6.0 exFAT FS variants**. Choose the
matching firmware in the Windows or Linux patcher and supply your own original
FS dump. Its normalized fingerprint must match exactly; generated KIPs and console
keys are never included in releases.

For 23.5.0, keep the official Hekate 6.5.5 `bootloader/sys/emummc.kipm`.
For 23.6.0 emuMMC, install the bundled `bootloader/sys/usbcart-emummc-2360.kipm`
with the matching compatibility payload. This module is built from the complete,
pinned upstream source in [emummc/](emummc/UPSTREAM.md). Its driver code and FS
offsets are unchanged. Normal 23.6.0 emuMMC entries also use this module; normal
sysNAND entries retain their usual boot path. Older supported firmware retains the
official emuMMC path. Atmosphère remains unchanged.

For `usbcart=1` entries, the loader verifies the selected NAND's FS fingerprint,
the generated KIP's full hash, the reserved module geometry and the matching
module's full hash. It selects the firmware-specific startup bridge and FS prefix.
An unsupported FS skips the USB Cart Mounter replacement and keeps the selected
NAND. A mismatched generated KIP or emuMMC module stops that boot.

Build from a path without spaces in the devkitPro shell:

```sh
bash bootloader/build_hekate.sh
```

Requirements: devkitARM, devkitA64, libnx, GNU Make, a host C compiler and Python 3.
The Windows release launcher stages these sources in a path without spaces.
The source-built module converter records its layout and generates the module hash
used by that build of Hekate; an unexpected geometry requires a new FS delta.

Outputs include Hekate, Nyx, the 23.6.0 emuMMC module and corresponding source
archives. The full release build includes all of these. The per-firmware delta,
layout JSON and layout header in `compat/` must describe the same generated KIP.
Normal compilation uses checked-in deltas and needs no FS dump.

Developer delta export, using your own matching original FS and module:

```sh
python bootloader/compat/export_release.py --fs /private/FS_exfat.kip1 \
  --emummc /private/matching-emummc.kipm --out build/compat-export
```

Offline fingerprint, hook, build and startup-bridge checks do not establish real
Switch compatibility. Firmware 23.6.0 still needs hardware boot and sleep/wake
validation on sysNAND and emuMMC.

See [LICENSE](LICENSE) and [emummc/LICENSE](emummc/LICENSE) for GPLv2 terms.
