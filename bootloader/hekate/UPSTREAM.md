# Included Hekate / Nyx source

Based on CTCaer/hekate 6.5.5, upstream commit
`9593272c54f8dc127a5a25f91e1ac90e1be6205d`.
Upstream: https://github.com/CTCaer/hekate

USB Cart Mounter modifications are already applied in this directory. See
`USB-Cart-Mounter-CHANGES.txt` and `../README.md`. The reference patch at
`../hekate-6.5.5.patch` records the changes against the pinned upstream source;
the normal build does not download Hekate or apply that patch again.

From the project root, run `bash bootloader/build_hekate.sh` with devkitARM,
GNU Make and a host C compiler installed. The script builds Hekate and Nyx with
`MODULEDIRS=`; the pinned upstream emuMMC source is built separately for 23.6.0. The official 23.5.0 module is retained.

This directory includes upstream source, resources and licenses. Generated
payload headers, build folders and binaries are excluded from Git. See `LICENSE`
for the GPLv2 license and the individual source notices for attribution.
