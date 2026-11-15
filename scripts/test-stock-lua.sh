#!/bin/sh
# Use a 32-bit ARM integer-optimized SqueezePlay Lua interpreter; no device writes.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
interpreter=${1:?Usage: test-stock-lua.sh /absolute/path/to/ARM/SqueezePlay/lua}
radio=${2:-$root/../SBStandalone}
runner=${QEMU_ARM:-qemu-arm}
"$runner" -cpu arm1136 "$interpreter" "$root/tests/local_playback/test_bridge.lua" "$root" "$radio/applet/StandaloneRadio/LocalFilePlayback.lua"
"$runner" -cpu arm1136 "$interpreter" "$root/tests/local_playback/test_stock_radio.lua" "$radio"
"$runner" -cpu arm1136 "$interpreter" "$root/tests/images/test_image_helper.lua" "$root" "$radio/applet/StandaloneRadio"
