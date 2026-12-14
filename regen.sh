#!/usr/bin/env bash

set -euo pipefail

cd -- "$(dirname "${BASH_SOURCE[0]}")"
out="$(mktemp -d)"
trap 'rm -rf -- "$out"' EXIT

# Array of device names
devices=("courbet")

# Loop through the devices
for device in "${devices[@]}"
do
    echo "Generating defconfig for $device"
    make ARCH=arm64 O="$out" "vendor/${device}_defconfig"
    make ARCH=arm64 O="$out" menuconfig
    cp "$out/.config" "arch/arm64/configs/vendor/${device}_defconfig"
    echo "Defconfig generated for $device"
    echo ""
done

echo "Defconfig generation completed for all devices."
