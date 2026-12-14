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

    defconfig="arch/arm64/configs/$target"
    test -s "$out/.config"
    if ! grep -Eq '^(# )?CONFIG_KSU[ =]' "$out/.config"; then
        sed -nE '/^(# )?CONFIG_KSU[ =_]/p' "$defconfig" >> "$out/.config"
    fi
    cp "$out/.config" "$defconfig"
    echo "Defconfig generated for $device"
    echo ""
done

echo "Defconfig generation completed for all devices."
