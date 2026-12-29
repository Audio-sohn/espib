#!/usr/bin/env python3
"""Packs a firmware build for a release and for the web installer.

    pack.py <build directory> <version> <output.zip>
"""
import json
import pathlib
import sys
import zipfile


def main():
    build, version, output = pathlib.Path(sys.argv[1]), sys.argv[2], sys.argv[3]
    args = json.loads((build / "flasher_args.json").read_text())
    files = sorted((int(offset, 0), build / name) for offset, name in args["flash_files"].items())

    # Separate parts: one merged file would overwrite the Wi-Fi settings between them
    manifest = {
        "name": "ESPIB",
        "version": version,
        "new_install_prompt_erase": True,       # an update can keep the settings
        "new_install_improv_wait_time": 0,      # not supported, do not wait for it
        "builds": [{
            "chipFamily": "ESP32-S3",
            "parts": [{"path": path.name, "offset": offset} for offset, path in files],
        }],
    }
    flash_args = [" ".join(args["write_flash_args"])]
    flash_args += [f"{offset:#x} {path.name}" for offset, path in files]

    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as z:
        for _, path in files:
            z.write(path, path.name)
        z.writestr("manifest.json", json.dumps(manifest, indent=2) + "\n")
        z.writestr("flash_args", "\n".join(flash_args) + "\n")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main()
