#!/usr/bin/env sh

set -eu

CDPATH='' cd -- "$(dirname -- "$0")"
out="$(mktemp -d)"
trap 'rm -rf -- "$out"' EXIT

for device in courbet
do
    echo "Generating defconfig for $device"
    target="vendor/${device}_defconfig"
    make ARCH=arm64 O="$out" LLVM=1 LLVM_IAS=1 "$target"
    make ARCH=arm64 O="$out" LLVM=1 LLVM_IAS=1 menuconfig
    cp "$out/.config" "arch/arm64/configs/$target"
    echo "Defconfig generated for $device"
    echo ""
done

echo "Defconfig generation completed for all devices."
