#!/bin/sh
set -eu
cd "$(dirname "$0")"
mkdir -p out
if [ "${1:-}" = host ]; then
    "${CXX:-c++}" -O2 -std=c++20 -Wall -Wextra -Werror main.cpp -o out/host-probe
    exec out/host-probe
fi
: "${DEVKITPRO:?Set DEVKITPRO to a devkitPro installation with switch-dev}"
export PATH="${DEVKITA64:-$DEVKITPRO/devkitA64}/bin:$DEVKITPRO/tools/bin:$PATH"
nx="$DEVKITPRO/libnx"
aarch64-none-elf-g++ -std=gnu++20 -O2 -Wall -Wextra -Werror -D__SWITCH__ \
  -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE \
  -ffunction-sections -fdata-sections -isystem "$nx/include" \
  -specs="$nx/switch.specs" -L"$nx/lib" main.cpp -lnx -lm -o out/probe.elf
nacptool --create "NativeU memory probe" "NativeU" "0.1.0" out/probe.nacp
elf2nro out/probe.elf out/probe.nro --icon="$nx/default_icon.jpg" --nacp=out/probe.nacp
