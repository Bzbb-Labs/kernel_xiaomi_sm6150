#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Compile the source-tree SMC mask condition and check both EL1 states."""

import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[4]
source = (root / "arch/arm64/kernel/cpufeature.c").read_text()
sysreg = (root / "arch/arm64/include/asm/sysreg.h").read_text()
condition = re.search(
    r"\t\tif \(cpuid_feature_extract_unsigned_field\(\n"
    r".*?~\(0xfULL << ID_ISAR4_SMC_SHIFT\);", source, re.S
).group()
names = ("ID_AA64PFR0_EL1_SHIFT", "ID_AA64PFR0_EL1_64BIT_ONLY",
         "ID_ISAR4_SMC_SHIFT")
defines = "\n".join(re.search(r"^#define " + name + r"\s+.*$", sysreg,
                             re.M).group() for name in names)
harness = r"""
#include <assert.h>
#include <stdint.h>
#define SYS_ID_AA64PFR0_EL1 1
#define SYS_ID_ISAR4_EL1 2
struct arm64_ftr_reg { uint64_t strict_mask; };
static struct arm64_ftr_reg reg;
static uint64_t pfr0;
static uint64_t read_sanitised_ftr_reg(int id)
{ assert(id == SYS_ID_AA64PFR0_EL1); return pfr0; }
static unsigned int cpuid_feature_extract_unsigned_field(uint64_t val, int shift)
{ return (val >> shift) & 0xf; }
static struct arm64_ftr_reg *get_arm64_ftr_reg(int id)
{ assert(id == SYS_ID_ISAR4_EL1); return &reg; }
static uint64_t mask_for(uint64_t features)
{
    pfr0 = features;
    reg.strict_mask = UINT64_MAX;
    CONDITION
    return reg.strict_mask;
}
int main(void)
{
    uint64_t mask = mask_for(0x12);
    unsigned int shift;

    assert(mask == (UINT64_MAX & ~(0xfULL << ID_ISAR4_SMC_SHIFT)));
    assert((0x11142 & mask) == (0x10142 & mask));
    for (shift = 0; shift < 64; shift += 4)
        if (shift != ID_ISAR4_SMC_SHIFT)
            assert(mask & (0xfULL << shift));
    assert(mask_for(0x22) == UINT64_MAX);
    assert(mask_for(0x02) == UINT64_MAX);
    return 0;
}
""".replace("CONDITION", condition)
with tempfile.TemporaryDirectory(prefix="arm64-smc-mask-") as directory:
    test = Path(directory) / "test.c"
    binary = Path(directory) / "test"
    test.write_text(defines + "\n" + harness)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(test), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("AArch32 SMC strict-mask assertions passed")
