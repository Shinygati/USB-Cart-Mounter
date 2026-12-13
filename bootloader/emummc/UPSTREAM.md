Based on https://github.com/m4xw/emuMMC at commit `4852243f8a9f4c90d0a06b01a2be5606c79b4a60`.

The Makefile builds the KIP directly; ../build_emummc.sh converts it with Python 3 and tools/kip_tool.py, so hactool and Python 2 are not required. No driver or FS-offset code is modified. The resulting module is used for firmware 23.6.0.
