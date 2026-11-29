#!/usr/bin/env python3
"""Inspect an FS KIP against the observed 23.5.0 exFAT text fingerprint.

This is an analysis tool, not a patcher. It never writes a bootable KIP.
"""
import argparse
import hashlib
import json
from pathlib import Path
from kip_tool import Kip


def branch_target(word, address):
    if word & 0x7C000000 != 0x14000000:
        return None
    displacement = word & 0x3FFFFFF
    if displacement & 0x2000000:
        displacement -= 0x4000000
    return address + displacement * 4


def inspect(kip_path, manifest_path):
    kip = Kip(kip_path.read_bytes())
    manifest = json.loads(manifest_path.read_text())
    text = kip.data[0]
    digest = hashlib.sha256(text).hexdigest()
    if kip.tid != int(manifest["program_id"], 16) or digest != manifest["text_sha256"]:
        raise ValueError("FS binary does not match the observed firmware fingerprint")
    results = []
    for candidate in manifest["observations"]:
        at = int(candidate["offset"], 16)
        expected = bytes.fromhex(candidate["prefix"])
        if text[at:at + len(expected)] != expected:
            raise ValueError(f"Unexpected bytes at {at:#x}")
        callers = []
        for address in range(0, len(text) - 3, 4):
            word = int.from_bytes(text[address:address + 4], "little")
            if branch_target(word, address) == at:
                callers.append(f"0x{address:x}")
        results.append({**candidate, "direct_callers": callers})
    return {"name": kip.name, "text_sha256": digest,
            "bootable_hook": False, "observations": results}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kip", type=Path)
    parser.add_argument("--manifest", type=Path, default=Path(__file__).resolve().parents[1] /
                        "fs_hook/firmware/23.5.0-exfat.json")
    args = parser.parse_args()
    try:
        print(json.dumps(inspect(args.kip, args.manifest), indent=2))
    except (ValueError, OSError, KeyError) as exc:
        parser.exit(1, f"FS inspection failed: {exc}\n")


if __name__ == "__main__":
    main()
