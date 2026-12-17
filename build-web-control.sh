#!/usr/bin/env bash
set -euo pipefail
export ARDUINO_DIRECTORIES_DATA="${ARDUINO_DIRECTORIES_DATA:-$HOME/workspace/arduino15}"
export ARDUINO_DIRECTORIES_DOWNLOADS="${ARDUINO_DIRECTORIES_DOWNLOADS:-$HOME/workspace/arduino15/staging}"
export ARDUINO_DIRECTORIES_USER="${ARDUINO_DIRECTORIES_USER:-$HOME/workspace/Arduino}"
unset ALL_PROXY all_proxy || true
CLI="${ARDUINO_CLI:-$HOME/workspace/tools/bin/arduino-cli}"
cd "$(dirname "$0")"

build_variant() {
  local name="$1"
  local flags="$2"
  echo "=== Build $name ($flags) ==="
  "$CLI" compile \
    --fqbn "esp32:esp32:esp32doit-devkit-v1" \
    --build-property "compiler.cpp.extra_flags=$flags" \
    --build-property "build.partitions=min_spiffs" \
    --build-property "upload.maximum_size=1966080" \
    --warnings none \
    --output-dir "$PWD/build-web-control/$name" \
    esp32_marauder
}

# Normal Web Control (no OLED hardware/libraries required at runtime).
build_variant "normal" "-DGENERIC_ESP32"

# OLED SSD1306 I2C (SDA GPIO21, SCL GPIO22, 0x3C) + joystick
# (VRX GPIO34, VRY GPIO35, SW GPIO32), LED merah GPIO26, LED biru GPIO27.
# Requires Adafruit SSD1306 + Adafruit GFX libraries.
build_variant "oled-joystick" "-DGENERIC_ESP32 -DMARAUDER_WEB_OLED_JOYSTICK"
