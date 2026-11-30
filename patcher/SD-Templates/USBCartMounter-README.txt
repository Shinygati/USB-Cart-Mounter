USB Cart Mounter - play NSP/NSZ/XCI/XCZ from USB or MicroSD as a game card (firmware 23.5.0 exFAT)

Boot:      hekate -> "USB Cart Mounter - SYS" for sysNAND, or "USB Cart Mounter - EMU" for emuMMC
           (bootloader/ini/usbcart.ini). The EMU entry is provided but untested:
           confirm a game mounts and launches before relying on it.
Mount:     Ultrahand -> USB Cart Mounter -> Game source -> USB hard drive or MicroSD.
           USB drives must be exFAT. MicroSD can be FAT32 or exFAT; place games inside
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
Keys:      REQUIRED. Put Lockpick_RCM's prod.keys in the SD card root (sd:/prod.keys; also
           looked for in sd:/switch/ and sd:/config/usbcart/). Nothing mounts without it. The file
           is checked (its keys must match its master keys); a missing or bad file is looked
           for again on every mount, so no reboot is needed after copying it. A game whose
           NCAs the keys cannot decrypt, or that needs a newer key generation, is refused:
           dump prod.keys again with Lockpick_RCM after a system update.
           With it, eShop (title-key) NSPs are served the way a real cartridge stores them.
           prod.keys holds keys unique to your console: never share it.
Status:    sd:/config/usbcart/fs_status.txt and fs_trace.txt

Old test files you can delete from the SD card:
  bootloader/ini/vcm_fs_test_2350.ini      atmosphere/kips/vcm-fs-test/
  switch/.overlays/vcm.ovl                 config/vcm/

atmosphere/kips/usbcart/fs.kip is built from your own console's FS: keep this zip private.
