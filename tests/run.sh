#!/bin/sh
set -eu

json=firmware/.pio/libdeps/lilygo-t5-s3/ArduinoJson/src
if [ ! -f "$json/ArduinoJson.h" ]; then
  echo 'Run npm run firmware:build first to install ArduinoJson.' >&2
  exit 1
fi

for script in scripts/*.mjs; do
  node --check "$script"
done

for src in tests/test_*.cpp; do
  binary="firmware/.pio/$(basename "$src" .cpp)"
  echo "Testing $src"
  "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I "$json" "$src" -o "$binary"
  "$binary"
done

python3 tests/test_provision_usb.py
