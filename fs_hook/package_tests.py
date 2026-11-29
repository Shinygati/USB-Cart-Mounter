#!/usr/bin/env python3
"""Package the local FS integration builds; never install to an SD card."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import zipfile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0,str(ROOT/"tools"))
from kip_tool import Kip
from build_payload import check_source, BUILD_REVISION
MODES = ("virtual", "trace")
INI = """[USB Cart Mounter R7b virtual - SYS]
pkg3=atmosphere/package3
kip1=atmosphere/kips/usbcart-fs-test/fs-virtual.kip
emummc_force_disable=1

[USB Cart Mounter R7b trace - SYS]
pkg3=atmosphere/package3
kip1=atmosphere/kips/usbcart-fs-test/fs-trace.kip
emummc_force_disable=1
"""


def package(destination, source_fs, builds):
    files = {}
    reports = {}
    original = Kip(source_fs.read_bytes())
    manifest = json.loads((ROOT/"fs_hook/firmware/23.5.0-exfat-runtime.json").read_text())
    check_source(original,manifest)
    for mode in MODES:
        folder = builds / mode
        report = json.loads((folder / "build-report.json").read_text())
        path = folder / ("fs-usbcart-"+mode+".kip")
        data = path.read_bytes()
        if (report["mode"] != mode or report["virtual_mount"] != (mode == "virtual")
                or report.get("build_revision") != BUILD_REVISION or not report["patches"]
                or hashlib.sha256(data).hexdigest() != report["output_sha256"]):
            raise ValueError("Payload report and binary disagree")
        files["atmosphere/kips/usbcart-fs-test/fs-"+mode+".kip"] = data
        reports[mode] = report
    # R3: FS serves its own status ("ucart:fs"); cm_usb writes sd:/config/usbcart/fs_status.txt.
    # No probe NRO or probe sysmodule is involved any more.
    files["bootloader/ini/usbcart_fs_test_2350.ini"] = INI.encode()
    files["USBCartMounter-FS-TEST-INSTRUCTIONS.md"] = (ROOT / "fs_hook/TESTING.md").read_bytes()
    files["USBCartMounter-FS-TEST-LICENSES/libnx-LICENSE.md"] = (ROOT / "fs_hook/licenses/libnx-LICENSE.md").read_bytes()
    files["USBCartMounter-FS-TEST-BUILD.json"] = (json.dumps(reports,indent=2)+"\n").encode()
    manifest = {name: hashlib.sha256(data).hexdigest() for name,data in files.items()}
    files["USBCartMounter-FS-TEST-SHA256.json"] = (json.dumps(manifest,indent=2)+"\n").encode()
    destination.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(destination,"w",zipfile.ZIP_DEFLATED) as archive:
        for name,data in files.items():
            archive.writestr(name,data)
    print(f"Packaged {destination}; R7 virtual + trace entries; status via ucart:fs and cm_usb.")


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out",type=Path,required=True)
    parser.add_argument("--source-fs",type=Path,default=ROOT/"build/fs.kip")
    parser.add_argument("--builds",type=Path,default=ROOT/"fs_hook/build",help="folder holding virtual/ and trace/")
    args=parser.parse_args()
    package(args.out.resolve(),args.source_fs.resolve(),args.builds.resolve())
