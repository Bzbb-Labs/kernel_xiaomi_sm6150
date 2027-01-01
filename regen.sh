#!/bin/bash

set -euo pipefail

kernel_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd -- "$kernel_dir"

if [[ -n "${CLANG_PATH:-}" ]]; then
    export PATH="$CLANG_PATH/bin:$PATH"
elif [[ -d "$kernel_dir/clang/bin" ]]; then
    export PATH="$kernel_dir/clang/bin:$PATH"
elif [[ -n "${GITHUB_WORKSPACE:-}" && -d "$GITHUB_WORKSPACE/clang/bin" ]]; then
    export PATH="$GITHUB_WORKSPACE/clang/bin:$PATH"
fi

make_args=(
    ARCH=arm64
    LLVM=1
    LLVM_IAS=1
    KCONFIG_CONFIG=.config
    CC="${CLANG:-clang}"
    CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"
    CROSS_COMPILE_ARM32="${CROSS_COMPILE_ARM32:-arm-linux-gnueabi-}"
)

# Keep regeneration separate from an existing kernel build.
out_dir="out"
trap 'rm -rf -- "$out_dir"' EXIT

devices=("courbet")

for device in "${devices[@]}"; do
    echo "Generating defconfig for $device"
    make "${make_args[@]}" O="$out_dir" "vendor/${device}_defconfig"
    make "${make_args[@]}" O="$out_dir" menuconfig
    cp -- "$out_dir/.config" "arch/arm64/configs/vendor/${device}_defconfig"
    echo "Defconfig generated for $device"
    echo ""
done

echo "Defconfig generation completed for all devices."
