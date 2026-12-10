#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Assemble the web-flasher site: the page, the firmware images and the
ESP Web Tools manifests that point at them.

    flasher/make_site.py --version v1.0 --out _site \
        --leaf-tcu path/to/leaf-tcu.factory.bin \
        --obd-scanner path/to/obd-scanner.factory.bin

Either image may be omitted; its install button is then disabled on the page.
Both images are complete flash images that start at offset 0 (bootloader,
partition table and application merged).
"""
import argparse
import json
import pathlib
import shutil

HERE = pathlib.Path(__file__).resolve().parent

FIRMWARES = {
    "leaf-tcu": {
        "name": "Leaf TCU",
        # ESPHome image with Improv: the page offers Wi-Fi setup after flashing.
        "extra": {},
    },
    "obd-scanner": {
        "name": "OBD Scanner",
        # No Improv in this firmware; do not make the user wait for it.
        "extra": {"new_install_improv_wait_time": 0},
    },
}


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--version", required=True)
    ap.add_argument("--out", required=True, type=pathlib.Path)
    ap.add_argument("--leaf-tcu", type=pathlib.Path)
    ap.add_argument("--obd-scanner", type=pathlib.Path)
    args = ap.parse_args()

    args.out.mkdir(parents=True, exist_ok=True)
    available = {}
    for key, meta in FIRMWARES.items():
        image = getattr(args, key.replace("-", "_"))
        if image is None:
            continue
        if not image.is_file():
            raise SystemExit(f"{key}: {image} not found")
        bin_name = f"{key}.factory.bin"
        shutil.copyfile(image, args.out / bin_name)
        manifest = {
            "name": meta["name"],
            "version": args.version,
            "new_install_prompt_erase": True,
            **meta["extra"],
            "builds": [{"chipFamily": "ESP32-C6", "parts": [{"path": bin_name, "offset": 0}]}],
        }
        (args.out / f"manifest-{key}.json").write_text(json.dumps(manifest, indent=2) + "\n")
        available[key] = {"size": image.stat().st_size}

    page = (HERE / "index.html").read_text()
    info = {"version": args.version, "firmwares": available}
    page = page.replace("/*SITE_INFO*/null", json.dumps(info))
    (args.out / "index.html").write_text(page)
    print(f"site written to {args.out}: version {args.version}, firmwares: {', '.join(available) or 'none'}")


if __name__ == "__main__":
    main()
