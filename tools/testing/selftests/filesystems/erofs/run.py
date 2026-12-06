#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Generate real EROFS images and validate the backport in an isolated VM."""
import argparse
import gzip
import os
from pathlib import Path
import random
import stat
import struct
import subprocess


def fnv(data):
    value = 14695981039346656037
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return value


def cpio(entries):
    result = bytearray()
    for ino, (name, mode, data, major, minor) in enumerate(entries, 1):
        name = name.encode() + b"\0"
        fields = [ino, mode, 0, 0, 1, 0, len(data), 0, 0, major, minor, len(name), 0]
        result.extend(b"070701" + b"".join(f"{n:08x}".encode() for n in fields))
        result.extend(name)
        result.extend(b"\0" * (-len(result) % 4))
        result.extend(data)
        result.extend(b"\0" * (-len(result) % 4))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument("--mkfs", type=Path, required=True)
    parser.add_argument("--workdir", type=Path, required=True)
    parser.add_argument("--prepare-only", action="store_true")
    parser.add_argument("--qemu", default="qemu-system-aarch64")
    parser.add_argument("--cc", default="aarch64-linux-gnu-gcc")
    args = parser.parse_args()
    work = args.workdir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    source = work / "source"
    source.mkdir(exist_ok=True)
    (source / "tails").mkdir(exist_ok=True)
    rng = random.Random(6150)
    files = {
        "payload.bin": b"EROFS courbet backport verification\n" * 90000 + bytes(range(256)) * 17,
        "noise.bin": rng.randbytes(262144),
        "mixed.bin": (rng.randbytes(4096) + b"duplicate extent\n" * 8192) * 5,
        "empty.bin": b"",
        "acl.bin": b"named POSIX ACL user can read this\n",
    }
    for i in range(96):
        files[f"tails/tail-{i:03}.bin"] = (f"tail-{i:03}:".encode() + b"fragment-data-" * 97)[:100 + i * 11]
    files["copy.bin"] = files["mixed.bin"]
    manifest = []
    for name, data in files.items():
        (source / name).write_bytes(data)
        manifest.append(f"{name} {len(data)} {fnv(data):016x}\n")
    if not (source / "link").is_symlink():
        (source / "link").symlink_to("payload.bin")
    os.setxattr(source / "payload.bin", "user.android.erofs.test.key", b"backport-ok!")
    acl = struct.pack("<I", 2)
    for tag, perm, uid in [(1, 6, 0xffffffff), (2, 4, 12345), (4, 0, 0xffffffff), (16, 4, 0xffffffff), (32, 0, 0xffffffff)]:
        acl += struct.pack("<HHI", tag, perm, uid)
    os.setxattr(source / "acl.bin", "system.posix_acl_access", acl)
    variants = [
        ("legacy_lz4", ["-zlz4hc", "-Elegacy-compress"]),
        ("plain", []),
        ("plain_noinline", ["-Enoinline_data"]),
        ("lz4_tailpacking", ["-zlz4hc", "-C65536", "-Eztailpacking"]),
        ("lz4_dedupe", ["-zlz4hc", "-C65536", "-Ededupe"]),
        ("lz4_modern", ["-zlz4hc", "-C65536", "-Eztailpacking,fragments,dedupe", "--xattr-prefix=user.android."]),
        ("all_fragments", ["-zlz4hc", "-C65536", "-Eall-fragments"]),
        ("lzma", ["-zlzma", "-C65536", "-Eztailpacking,fragments"]),
        ("deflate", ["-zdeflate", "-C65536", "-Eztailpacking,fragments"]),
        ("zstd", ["-zzstd", "-C65536", "-Eztailpacking,fragments,dedupe", "--xattr-prefix=user.android."]),
        ("chunked", ["--chunksize=65536"]),
    ]
    images, tests = [], []
    with (work / "mkfs.log").open("w") as log:
        for name, options in variants:
            image = work / (name + ".img")
            subprocess.run([str(args.mkfs.resolve()), "-T1700000000", "--all-root", *options, str(image), str(source)], check=True, stdout=log, stderr=subprocess.STDOUT)
            blob = image.read_bytes()
            incompat = struct.unpack_from("<I", blob, 1024 + 80)[0]
            print(f"{name}: feature_incompat=0x{incompat:x}", flush=True)
            images.append(image)
            tests.append((name, "cache_strategy=readaround"))
    for label, offset, fmt, value in [
        ("reject_feature", 80, "<I", 0x80000000),
        ("reject_algorithm", 84, "<H", 0x8000),
    ]:
        blob = bytearray((work / "lz4_modern.img").read_bytes())
        compat = struct.unpack_from("<I", blob, 1024 + 8)[0]
        struct.pack_into("<I", blob, 1024 + 8, compat & ~1)
        struct.pack_into(fmt, blob, 1024 + offset, value)
        image = work / (label + ".img")
        image.write_bytes(blob)
        images.append(image)
        tests.append((label, "cache_strategy=readaround"))
    init = work / "init"
    subprocess.run([args.cc, "-static", "-O2", "-Wall", "-Wextra", "-o", str(init), str(Path(__file__).with_name("init.c"))], check=True)
    entries = [(p, stat.S_IFDIR | 0o755, b"", 0, 0) for p in ["dev", "proc", "sys", "mnt"]]
    entries += [
        ("dev/console", stat.S_IFCHR | 0o600, b"", 5, 1),
        ("init", stat.S_IFREG | 0o755, init.read_bytes(), 0, 0),
        ("manifest", stat.S_IFREG | 0o644, "".join(manifest).encode(), 0, 0),
        ("tests", stat.S_IFREG | 0o644, "".join(f"{name} /dev/vd{chr(97+i)} {options}\n" for i, (name, options) in enumerate(tests)).encode(), 0, 0),
        ("TRAILER!!!", 0, b"", 0, 0),
    ]
    initrd = work / "initramfs.cpio.gz"
    initrd.write_bytes(gzip.compress(cpio(entries), mtime=0))
    if args.prepare_only:
        print("Prepared VM inputs:", work)
        return
    command = [args.qemu, "-machine", "virt,gic-version=3", "-accel", "tcg,thread=multi", "-cpu", "cortex-a76", "-smp", "4", "-m", "1024", "-nographic", "-no-reboot", "-kernel", str(args.kernel.resolve()), "-initrd", str(initrd), "-append", "earlycon=pl011,mmio32,0x09000000 console=ttyAMA0 rdinit=/init panic=-1 nokaslr"]
    for image in images:
        command += ["-drive", f"file={image},format=raw,if=virtio,readonly=on"]
    logpath = work / "qemu.log"
    with logpath.open("w") as log:
        result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, timeout=240)
    output = logpath.read_text(errors="replace")
    for line in output.splitlines():
        if any(word in line for word in ("TEST", "PASS", "FAIL", "BUG:", "Kernel panic", "erofs:")):
            print(line)
    print("Full VM log:", logpath)
    if result.returncode or f"EROFS_BACKPORT_TEST: PASS ({len(images)} images)" not in output:
        print("\n".join(output.splitlines()[-35:]))
        raise SystemExit(1)


if __name__ == "__main__":
    main()
