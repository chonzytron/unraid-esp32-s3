#!/bin/sh
# Builds the firmware with Espressif's own Docker image. Needs only docker and git.
# Results: build/unraid-dashboard-full.bin (first flash) and build/unraid-dashboard.bin (updates)
set -e
cd "$(dirname "$0")"
[ -d components/lvgl ] || git clone -q --depth 1 -b v9.4.0 https://github.com/lvgl/lvgl.git components/lvgl
docker run --rm -v "$PWD":/project -w /project -u "$(id -u):$(id -g)" -e HOME=/tmp espressif/idf:v5.4.2 sh -c \
  'idf.py build && idf.py merge-bin -o unraid-dashboard-full.bin'
