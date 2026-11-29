USB Cart Mounter - play NSP/NSZ/XCI from an exFAT USB drive as a game card (firmware 23.5.0 exFAT)

Boot:      hekate -> "USB Cart Mounter - SYS" for sysNAND, or "USB Cart Mounter - EMU" for emuMMC
           (bootloader/ini/usbcart.ini). The EMU entry is provided but untested:
           confirm a game mounts and launches before relying on it.
Mount:     Ultrahand -> USB Cart Mounter -> pick a game on the USB drive -> wait for "ready".
Play:      no cartridge needed: HOME shows the USB game as soon as the overlay inserts it.
           Leave the cartridge slot empty (USB Cart Mounter refuses to insert while a cartridge is in).
Sleep:     the virtual card is ejected when the console sleeps; insert it again after waking.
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
