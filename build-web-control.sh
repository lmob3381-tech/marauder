#!/usr/bin/env bash
set -euo pipefail
export ARDUINO_DIRECTORIES_DATA="${ARDUINO_DIRECTORIES_DATA:-$HOME/workspace/arduino15}"
export ARDUINO_DIRECTORIES_DOWNLOADS="${ARDUINO_DIRECTORIES_DOWNLOADS:-$HOME/workspace/arduino15/staging}"
export ARDUINO_DIRECTORIES_USER="${ARDUINO_DIRECTORIES_USER:-$HOME/workspace/Arduino}"
unset ALL_PROXY all_proxy || true
CLI="${ARDUINO_CLI:-$HOME/workspace/tools/bin/arduino-cli}"
cd "$(dirname "$0")"
"$CLI" compile \
  --fqbn "esp32:esp32:esp32doit-devkit-v1" \
  --build-property "compiler.cpp.extra_flags=-DGENERIC_ESP32" \
  --build-property "build.partitions=min_spiffs" \
  --build-property "upload.maximum_size=1966080" \
  --warnings none \
  --output-dir "$PWD/build-web-control" \
  esp32_marauder
