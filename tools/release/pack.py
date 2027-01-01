#!/usr/bin/env python3
"""Packs firmware builds for a release and for the web installer.

    pack.py <version> <output.zip> <build directory>...

One build directory per chip. Each chip has its own directory in the ZIP file.
"""
import json
import pathlib
import sys
import zipfile

# Names of the chips in the installer
FAMILIES = {"esp32": "ESP32", "esp32s3": "ESP32-S3"}


def main():
    version, output, builds = sys.argv[1], sys.argv[2], [pathlib.Path(d) for d in sys.argv[3:]]
    manifest = {
        "name": "ESPIB",
        "version": version,
        "new_install_prompt_erase": True,       # an update can keep the settings
        "new_install_improv_wait_time": 0,      # not supported, do not wait for it
        "builds": [],
    }

    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as z:
        for build in builds:
            args = json.loads((build / "flasher_args.json").read_text())
            chip = args["extra_esptool_args"]["chip"]
            files = sorted((int(offset, 0), build / name) for offset, name in args["flash_files"].items())

            # Separate parts: one merged file would overwrite the Wi-Fi settings between them
            manifest["builds"].append({
                "chipFamily": FAMILIES[chip],
                "parts": [{"path": f"{chip}/{path.name}", "offset": offset} for offset, path in files],
            })
            flash_args = [" ".join(args["write_flash_args"])]
            flash_args += [f"{offset:#x} {path.name}" for offset, path in files]
            for _, path in files:
                z.write(path, f"{chip}/{path.name}")
            z.writestr(f"{chip}/flash_args", "\n".join(flash_args) + "\n")
        z.writestr("manifest.json", json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    main()
