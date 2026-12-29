#!/bin/sh
# Puts the installer page together in web/_site.
#   build.sh <firmware.zip of a release, see tools/release/pack.py>
set -eu
zip=$(realpath "$1")
cd "$(dirname "$0")"

npm ci --ignore-scripts
rm -rf _site
mkdir -p _site/firmware
cp index.html style.css logo.svg icon.svg app.js bridge.js _site/
cp -r node_modules/esp-web-tools/dist/web _site/esp-web-tools
cp node_modules/esp-web-tools/LICENSE _site/esp-web-tools/
unzip -q "$zip" -d _site/firmware
