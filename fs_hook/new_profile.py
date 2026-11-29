#!/usr/bin/env python3
"""Start a firmware profile for a new system version.

Reads a new firmware's FS (an INI1 from a hekate Package1/2 dump, or an FS .kip/.kip1 taken
out of one), writes it where the build expects it (build/fs.kip), and writes a skeleton profile
at fs_hook/firmware/<name>-runtime.json with the automatic parts already filled in:
the segment fingerprints, memory ranges, program id and kernel-capability hash.

What it does NOT do is find the patch sites. The hook offsets and the core offsets are left as
"TODO" for you to fill in by hand (see PORTING.md) after locating them in the new FS; the NCA
header signature-check offset is deliberately left to you as well. build_payload.py refuses to
build until they are real, so an unfinished profile fails loudly rather than making a bad KIP.

    python3 fs_hook/new_profile.py <new FS dump> <name>     e.g. ... ini1.bin 24.0.0-exfat

Everything here is derived from, and operates on, Nintendo's FS: keep the dump, build/fs.kip and
any new-firmware profile private (they are git-ignored).
"""
import argparse
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from kip_tool import Kip, parse_ini1

FS_PROGRAM_ID = 0x0100000000000000
REFERENCE = ROOT / "fs_hook/firmware/23.5.0-exfat-runtime.json"
TODO = "TODO: find in the new FS (see PORTING.md)"


def load_fs(path):
    """(Kip, stored KIP1 bytes) for FS, from an INI1 / pkg2 dir / .kip / .kip1."""
    path = Path(path)
    if path.is_dir():
        for candidate in (path / "ini1.bin", path / "pkg2" / "ini1.bin"):
            if candidate.is_file():
                path = candidate
                break
        else:
            raise SystemExit(f"{path}: no ini1.bin (hekate writes backup/<id>/pkg2/ini1.bin)")
    raw = path.read_bytes()
    if raw[:4] == b"INI1":
        for kip, stored in parse_ini1(raw):
            if kip.tid == FS_PROGRAM_ID:
                return kip, stored
        raise SystemExit(f"{path}: this INI1 has no FS")
    kip = Kip(raw)
    if kip.tid != FS_PROGRAM_ID:
        raise SystemExit(f"{path}: {kip.name} is not FS")
    return kip, raw[:kip.size]


def skeleton(kip, name):
    reference = json.loads(REFERENCE.read_text())
    digest = lambda b: hashlib.sha256(b).hexdigest()
    todo_map = lambda d: {k: TODO for k in d}
    profile = {
        "firmware": name,
        "profile_version": reference.get("profile_version", 2),
        "ported_from": reference["firmware"],
        "program_id": hex(kip.tid),
        "segment_sha256": [digest(seg) for seg in kip.data],
        "segment_ranges": [list(kip.segs[i][:2]) for i in range(4)],
        "capabilities_sha256": digest(bytes(kip.header[0x80:])),
        # --- everything below is a patch site: fill it in by hand (PORTING.md) ---
        "prologues": todo_map(reference["prologues"]),
        "hooks": todo_map(reference["hooks"]),
        "wide_trace": todo_map(reference.get("wide_trace", {})),
        "rtld_skip": {"offset": TODO, "word": TODO, "next_region": TODO},
        "module_end_adrp": {"offset": TODO, "words": [TODO, TODO]},
        "nca_header_sign1_branch": {"offset": TODO, "word": TODO,
                                    "note": "left to you; this is the signature-check site"},
        "hardware_tested": False,
        "virtual_mount": False,
    }
    return profile


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("dump", type=Path, help="new firmware FS: INI1, pkg2 dir, or FS .kip/.kip1")
    parser.add_argument("name", help="profile name, e.g. 24.0.0-exfat")
    args = parser.parse_args()

    kip, stored = load_fs(args.dump)
    (ROOT / "build").mkdir(exist_ok=True)
    fs_out = ROOT / "build/fs.kip"
    fs_out.write_bytes(stored)

    profile_path = ROOT / "fs_hook/firmware" / (args.name + "-runtime.json")
    if profile_path.exists():
        raise SystemExit(f"{profile_path} already exists; move it aside first")
    profile_path.write_text(json.dumps(skeleton(kip, args.name), indent=1) + "\n")

    text_hash = hashlib.sha256(kip.data[0]).hexdigest()
    print(f"FS for {args.name}: {fs_out}  (text sha256 {text_hash[:16]}...)")
    print(f"Profile skeleton: {profile_path}")
    print("\nFingerprints are filled in. Still TODO (by hand, see PORTING.md):")
    print("  - hooks + prologues: the game-card driver API functions, relocated in this FS")
    print("  - wide_trace, rtld_skip, module_end_adrp: the core sites")
    print("  - nca_header_sign1_branch: the signature-check site (left to you)")
    print("Then: port.bat build   (entry -> trace -> virtual + package).")


if __name__ == "__main__":
    main()
