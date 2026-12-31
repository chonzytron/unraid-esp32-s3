#!/bin/sh
# Builds the firmware with Espressif's own Docker image. Needs only docker and git.
# Result: build/unraid-dashboard-full.bin
set -e
cd "$(dirname "$0")"
[ -d components/lvgl ] || git clone -q --depth 1 -b v9.4.0 https://github.com/lvgl/lvgl.git components/lvgl
docker run --rm -v "$PWD":/project -w /project -e OWNER="$(id -u):$(id -g)" espressif/idf:v5.4.2 sh -ec '
  patch -s -d "$IDF_PATH" -p1 < rgb_panel.patch
  exec setpriv --reuid="${OWNER%:*}" --regid="${OWNER#*:}" --clear-groups env HOME=/tmp \
    sh -ec "idf.py build && idf.py merge-bin -o unraid-dashboard-full.bin"'
