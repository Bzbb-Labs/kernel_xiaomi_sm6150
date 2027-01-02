#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Exercise SD recovery source with stubbed card and host operations."""

import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[5]
source = (root / "drivers/mmc/core/sd.c").read_text()
card_h = (root / "drivers/mmc/core/card.h").read_text()


def block(text, marker):
    start = text.index(marker)
    brace = text.index("{", start)
    depth = 0
    for end in range(brace, len(text)):
        depth += (text[end] == "{") - (text[end] == "}")
        if not depth:
            return text[start:end + 1]
    raise AssertionError(marker)


init = block(source, "static int mmc_sd_init_card(")
attach = block(source, "int mmc_attach_sd(")
uhs = block(source, "static int mmc_sd_init_uhs_card(")
resume = block(source, "static int _mmc_sd_resume(")
cid = block(source, "static int __mmc_sd_get_cid(")
retry_loop = "retries = 5;\n" + block(attach, "while (retries)")
guard = block(init, "if (retry && retry->current_limit_timeouts")
old_guard = block(init, "if (oldcard)")
timeout = block(uhs, "if (err == -ETIMEDOUT && retry)")
skip = re.search(r"bool skip_uhs = .*?;", init, re.S).group()
remember = re.search(r"if \(skip_uhs\)\s+card->state \|=.*?;", init).group()
ocr = re.search(r"if \(skip_uhs\).*?ocr \|= SD_OCR_S18R;", cid, re.S).group()
resume_guard = re.search(r"if \(err\)\s+goto out;\s+"
                         r"mmc_card_clr_suspended\(host->card\);", resume).group()
state = re.search(r"^#define MMC_STATE_SD_NO_UHS\s+\S+", card_h, re.M).group()
harness = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <errno.h>
#include <string.h>
typedef uint32_t u32;
STATE
#define MMC_SIGNAL_VOLTAGE_330 0
#define SD_OCR_S18R (1U << 24)
RETRY_STRUCT;
struct mmc_card { unsigned int state; u32 raw_cid[4]; } saved;
struct mmc_host {
    struct { int signal_voltage; } ios;
    struct mmc_card *card;
} device;
static int calls, cycles, powered, warnings, fallback, voltage;
static int errors[6], replace_at;
static unsigned int timeout_stages;
#define pr_warn(...) (++warnings)
#define mmc_host_uhs(host) 1
static void mmc_power_off(struct mmc_host *host)
{ (void)host; powered = 0; }
static void usleep_range(int low, int high)
{ assert(low == 5000 && high == 5500); }
static void mmc_power_up(struct mmc_host *host, u32 rocr)
{ (void)rocr; assert(!powered); powered = 1; cycles++;
  host->ios.signal_voltage = voltage; }
static void mmc_select_voltage(struct mmc_host *host, u32 rocr)
{ (void)host; (void)rocr; assert(powered); }
static int mmc_sd_init_card(struct mmc_host *host, u32 rocr,
                           struct mmc_card *oldcard, struct sd_init_retry *retry)
{
    SKIP
    u32 cid[4] = { replace_at >= 0 && calls >= replace_at ? 2 : 1, 0, 0, 0 };
    struct mmc_card fresh = { 0 }, *card = &fresh;
    int call = calls++, err = errors[call];
    (void)rocr;
    GUARD
    OLD_GUARD
    memcpy(card->raw_cid, cid, sizeof(cid));
    if (skip_uhs) {
        fallback++;
        if (!oldcard) assert(cycles >= 5 && powered && warnings == 1);
    }
    if (timeout_stages & (1U << call)) { TIMEOUT }
    if (!err) {
        REMEMBER
        saved = *card;
        host->card = &saved;
    }
    return err;
}
static int attach(void)
{
    int retries, err;
    u32 rocr = 0;
    struct sd_init_retry retry = { 0 };
    struct mmc_host *host = &device;
    RETRY_LOOP
    return err;
}
static u32 request_ocr(bool skip_uhs)
{
    u32 ocr = SD_OCR_S18R;
    int retries = 1;
    OCR
    return ocr;
}
static int resume_result(int err)
{
    struct mmc_host *host = &device;
    RESUME_GUARD
    err = 0; /* Successful clock-scaling resume must not hide init errors. */
out:
    return err;
}
static void reset(int error, unsigned int stages)
{
    unsigned int i;
    for (i = 0; i < 6; i++) errors[i] = error;
    calls = cycles = warnings = fallback = 0;
    powered = 1;
    replace_at = -1;
    voltage = MMC_SIGNAL_VOLTAGE_330;
    timeout_stages = stages;
    memset(&device, 0, sizeof(device));
    memset(&saved, 0, sizeof(saved));
}
int main(void)
{
    struct mmc_card oldcard = { .state = MMC_STATE_SD_NO_UHS,
                               .raw_cid = { 1, 0, 0, 0 } };
    reset(-ETIMEDOUT, 0x1f);
    errors[5] = 0;
    assert(attach() == 0 && calls == 6 && cycles == 5 && fallback == 1);
    assert(saved.state & MMC_STATE_SD_NO_UHS);
    reset(-ETIMEDOUT, 0x1f);
    errors[5] = -EIO;
    assert(attach() == -EIO && calls == 6 && warnings == 1);
    reset(-ETIMEDOUT, 0);
    assert(attach() == -ETIMEDOUT && calls == 5 && warnings == 0);
    reset(-ETIMEDOUT, 1);
    assert(attach() == -ETIMEDOUT && calls == 5 && warnings == 0);
    reset(-EIO, 0x1f);
    assert(attach() == -EIO && calls == 5 && warnings == 0);
    reset(-ETIMEDOUT, 0x1f);
    voltage = 1;
    assert(attach() == -ETIMEDOUT && calls == 5 && warnings == 0);
    reset(-ETIMEDOUT, 3);
    replace_at = 1;
    assert(attach() == -ETIMEDOUT && calls == 5 && warnings == 0);
    reset(-ETIMEDOUT, 0x1f);
    replace_at = 5;
    assert(attach() == -ENOENT && calls == 6 && fallback == 0);
    reset(0, 0);
    assert(attach() == 0 && calls == 1 && warnings == 0);
    assert(!(saved.state & MMC_STATE_SD_NO_UHS));
    reset(0, 0);
    assert(mmc_sd_init_card(&device, 0, &oldcard, NULL) == 0);
    assert(fallback == 1 && (saved.state & MMC_STATE_SD_NO_UHS));
    reset(0, 0);
    replace_at = 0;
    assert(mmc_sd_init_card(&device, 0, &oldcard, NULL) == -ENOENT);
    reset(-ETIMEDOUT, 1);
    assert(mmc_sd_init_card(&device, 0, NULL, NULL) == -ETIMEDOUT);
    assert(request_ocr(true) == 0 && request_ocr(false) == SD_OCR_S18R);
    saved.state = 1;
    device.card = &saved;
    assert(resume_result(-EIO) == -EIO && saved.state == 1);
    assert(resume_result(-ETIMEDOUT) == -ETIMEDOUT && saved.state == 1);
    assert(resume_result(-ENOENT) == -ENOENT && saved.state == 1);
    assert(resume_result(0) == 0 && saved.state == 0);
    return 0;
}
"""
parts = {
    "STATE": state,
    "RETRY_STRUCT": block(source, "struct sd_init_retry"),
    "SKIP": skip, "GUARD": guard, "OLD_GUARD": old_guard,
    "TIMEOUT": timeout, "REMEMBER": remember, "RETRY_LOOP": retry_loop,
    "OCR": ocr, "RESUME_GUARD": resume_guard,
}
harness = "#define mmc_card_clr_suspended(card) ((card)->state = 0)\n" + harness
for token in sorted(parts, key=len, reverse=True):
    harness = re.sub(r"\b" + token + r"\b", lambda match: parts[token], harness)
with tempfile.TemporaryDirectory(prefix="mmc-sd-init-") as directory:
    test = Path(directory) / "test.c"
    binary = Path(directory) / "test"
    test.write_text(harness)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c99", "-Wall", "-Wextra", "-Werror", str(test),
                    "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("SD init retry, CID replacement and resume assertions passed")
