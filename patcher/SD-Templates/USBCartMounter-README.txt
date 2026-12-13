USB Cart Mounter - play NSP/NSZ/XCI/XCZ from USB or MicroSD as a game card (firmware 23.5.0 or 23.6.0 exFAT)

Boot:      Keep official hekate 6.5.5 support files, including the unchanged
           bootloader/sys/emummc.kipm. Copy the bundled SD-Files contents to the SD root,
           including bootloader/sys/nyx.bin, bootloader/update.bin and atmosphere/reboot_payload.bin.
           Launch bootloader/payloads/USBCartMounter-hekate-6.5.5.bin from hekate's Payloads menu.
           The top-left tab keeps hekate v6.5.5, with USB Cart Mounter underneath for this loader.
           Open More configs -> USB Cart Mounter - SYS or EMU.
           Normal sysNAND/emuMMC entries retain their normal loading path; auto-mount is off.
USB:       Supported formats: FAT12/16/32, exFAT, NTFS and EXT2/3/4 (libusbhsfs GPL).
           The 23.5.0 / 23.6.0 exFAT firmware requirement is independent of the USB format.
Loading:   cm_usb owns background scans and caches completed lists. B returns to Ultrahand's list;
           scanning continues when you return to HOME. Reopen the overlay to see the results.
           Folder and game names wrap across lines and use the light-blue theme colour.
Fallback:  If the selected NAND's FS is not 23.5.0 or 23.6.0 exFAT, skip USB Cart Mounter and boot that
           same NAND normally (when supported by hekate). The overlay displays an unsupported-FS
           warning and disables mounting. Status: sd:/config/usbcart/boot_status.txt.
Testing:   This compatibility build passed compile/emulator checks; real Switch booting and
           sleep/wake still need validation. Atmosphere is unchanged; install the matching bundled emuMMC module for 23.6.0.
Mount:     Ultrahand -> USB Cart Mounter -> Game source -> USB hard drive or MicroSD.
           USB supports FAT12/16/32, exFAT, NTFS and EXT2/3/4. MicroSD can be FAT32 or exFAT; place games inside
           sd:/games (subfolders supported). Only this folder is scanned on MicroSD.
           Pick a game and wait for "ready". Changing source does not eject the current game.
Split:     Keep all parts together: Game.xc0/.xc1, Game.ns0/.ns1, or Game.xci.00/.01
           (also .nsp/.nsz/.xcz with .0/.1 or .00/.01). Game.nsp or Game.xci folders
           containing 00, 01, ... also work. Number consecutively from zero; no empty
           or missing parts. FAT32 parts must each be below 4 GiB. The list shows one game.
Play:      no cartridge needed: HOME shows the game as soon as the overlay inserts it.
           Leave the cartridge slot empty (USB Cart Mounter refuses to insert while a cartridge is in).
Sleep:     USB images prevent automatic sleep and eject when you put the console to sleep;
           insert again after waking. MicroSD images allow normal sleep and stay mounted.
Convert:   NSZ that USB Cart Mounter refuses (big compression window) -> open USB Cart Mounter Manager
           (switch/USBCartManager) from hbmenu -> Convert tab.
Manager:   Open switch/USBCartManager from hbmenu. On Games, A closes Manager and mounts
           the selected USB or sd:/games image. Wait for its game card icon on HOME.
           L/R switches to Convert, Updates and DLC. Use matching Manager/cm_usb files.
           Games and Convert share the overlay's cached list and background scan.
           On Convert, ZR selects NSP or XCI output (NSP/XCI/NSZ/XCZ input; no compressed
           output). NSP/NSZ to XCI requires prod.keys. NSZ to XCI uses temporary NSP space.
           Conversion refreshes the list and prefers the output even if the source is kept.
           Existing output files and split originals are kept.
Keys:      REQUIRED. One prod.keys is enough; sd:/switch/prod.keys can be shared with other
           homebrew. Search order: sd:/prod.keys, sd:/switch/prod.keys, then
           sd:/config/usbcart/prod.keys. The first file found is used; remove an obsolete
           SD-root copy when keeping keys in switch/. Nothing mounts without it. The file
           is checked (its keys must match its master keys); a missing or bad file is looked
           for again on every mount, so no reboot is needed after copying it. A game whose
           NCAs the keys cannot decrypt, or that needs a newer key generation, is refused:
           dump prod.keys again with Lockpick_RCM after a system update.
           With it, eShop (title-key) NSPs are served the way a real cartridge stores them.
           prod.keys holds keys unique to your console: never share it.
Status:    sd:/config/usbcart/fs_status.txt and fs_trace.txt

Configuration: sd:/config/usbcart/. Current files do not create a legacy VCM folder.
Remove old Virtual Game Card Manager overlays from switch/.overlays to avoid running an older build.

atmosphere/kips/usbcart/fs.kip is built from your own console's FS: keep this zip private.

Firmware: Select 23.5.0 or 23.6.0 exFAT in the patcher and use a matching original FS dump.
          For 23.6.0 emuMMC, install the bundled usbcart-emummc-2360.kipm with the matching
          compatibility payload. Keep the official emummc.kipm for 23.5.0.
          23.6.0 has passed offline checks; real Switch boot and sleep/wake are unverified.
