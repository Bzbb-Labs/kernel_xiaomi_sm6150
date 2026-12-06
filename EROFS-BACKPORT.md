# EROFS backport for courbet, Linux 4.14

The `erofs-backport` branch starts from `oem` revision
`bb7af0f5d23202f9d3072c149667eaed7702ee0d`.

The filesystem and MicroLZMA decoder come from Linux **6.6.164**, revision
`5988c32aec6c8c13172e7cbec889a6f68e1baf6c` of
https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git/.
The Zstandard on-disk configuration and decompression flow are based on
https://github.com/torvalds/linux/blob/v6.10/fs/erofs/decompressor_zstd.c,
adapted to the existing Linux 4.14 `ZSTD_*` streaming API.
Upstream SPDX identifiers and copyright notices are retained.

## Supported formats

- Legacy and modern LZ4/LZ4HC images, including large physical clusters.
- MicroLZMA, DEFLATE and Zstandard compression.
- Compressed inline tails, packed fragments and compressed data deduplication.
- Chunk-based files, holes, device tables and `device=` mount options.
- Extended xattr prefixes and xattr name filters, including SELinux xattrs.
- POSIX ACLs, symlinks, buffered reads, mmap and FIEMAP.

The supported incompatible feature mask is `0x7f`. Filesystem blocks must
match `PAGE_SIZE` (4096 bytes for `vendor/courbet_defconfig`). Newer formats
with additional incompatible bits still require further backports.
DAX, direct I/O and fscache on-demand reads are outside this backport.

The 4.14 adaptations use its legacy mount API, radix trees and page-based
address-space operations. No global VFS, MM or iomap APIs are replaced.
The XZ library is updated to supply the MicroLZMA decoder. Zstandard reuses
the kernel's existing decoder and retains its frame-format limitations.

## Build and use

`vendor/courbet_defconfig` enables EROFS, xattrs/ACLs and all four decoders.
Use the repository's usual compiler and build setup, for example:

```sh
make O=out ARCH=arm64 LLVM=1 LLVM_IAS=1 CC=clang \
  CROSS_COMPILE=aarch64-linux-gnu- CROSS_COMPILE_ARM32=arm-linux-gnueabi- \
  vendor/courbet_defconfig
make -j32 O=out ARCH=arm64 LLVM=1 LLVM_IAS=1 CC=clang \
  CROSS_COMPILE=aarch64-linux-gnu- CROSS_COMPILE_ARM32=arm-linux-gnueabi- \
  Image.gz dtbs
```

The optional external KernelSU checkout is not included in this repository;
attach it with the project's existing workflow when a KernelSU build is
required. A standalone build without that checkout produces a non-KernelSU
kernel.

For OrangeFox, replace the device tree's `prebuilt/Image.gz` with the newly
built kernel and rebuild the recovery. For an Android ROM bootloop, the ROM's
**boot image must also use the new kernel**. The recovery kernel and Android
boot kernel are separate on courbet. Keep the ROM's matching ramdisk, DTB,
DTBO, vendor modules and verified-boot configuration.

This backport does not establish the cause of an existing bootloop. Capture
`/sys/fs/pstore/*` after a failed Android boot and inspect the first-stage
mount failures, EROFS messages, panic and reboot reason. The ROM's first-stage
fstab must also contain EROFS entries for the partitions it actually uses.

## Runtime regression test

`tools/testing/selftests/filesystems/erofs/run.py` builds test images with
erofs-utils 1.8.10 and boots a supplied ARM64 4.14 `Image` under QEMU TCG.
It needs `qemu-system-aarch64`, `aarch64-linux-gnu-gcc` with static libc, and a
filesystem that permits user and POSIX ACL xattrs in the test work directory.

Start with `vendor/courbet_defconfig` in a separate output directory. Enable
`VIRTIO`, `VIRTIO_MMIO`, `VIRTIO_PCI`, `VIRTIO_BLK`, `PCI_HOST_GENERIC`,
`SERIAL_AMBA_PL011`, `SERIAL_AMBA_PL011_CONSOLE`, `ARM_GIC_V3`,
`EROFS_FS_DEBUG`, `DEVTMPFS`, `DEVTMPFS_MOUNT`, `PROC_FS`, `SYSFS`,
`POWER_RESET_SYSCON` and `POWER_RESET_SYSCON_POWEROFF`. Set `CMDLINE` to an
empty string, run `olddefconfig`, then build `Image`. This uses the courbet
kernel with virtual hardware drivers added for the VM; the production
defconfig remains separate. Disable `QCOM_EARLY_RANDOM` in the VM configuration
because the virtual machine does not implement Qualcomm's secure RNG calls.

```sh
python3 tools/testing/selftests/filesystems/erofs/run.py \
  --kernel /path/to/arm64/boot/Image \
  --mkfs /path/to/erofs-utils/mkfs/mkfs.erofs \
  --workdir /path/to/new-test-directory
```

The test verifies whole-file hashes, mmap, random reads, named-user ACLs,
xattrs and long prefixes, symlinks, FIEMAP, read-only behavior, remount,
concurrent reads and cache reclaim. It also checks rejection of unknown
format features and compression algorithms. The VM log is retained in the
test work directory. A VM pass validates the filesystem on 4.14; courbet
boot and recovery mount behavior still require testing on the device.
