#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Check QSEECOM probe bus setup against its optional feature flag."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[5]
source = (ROOT / "drivers/misc/qseecom.c").read_text()
probe = source[source.index("static int qseecom_probe("):]
parse_end = probe.index(";", probe.index("msm_bus_cl_get_pdata(pdev)")) + 1
parse_start = probe.rindex("if (", 0, parse_end)
parse = probe[parse_start:parse_end]
register_start = probe.index("if (qseecom.support_bus_scaling) {")
register_end = probe.index("\n\t}", register_start) + len("\n\t}")
register = probe[register_start:register_end]
error_end = probe.index(";", probe.index('pr_err("Unable to register bus client')) + 1
error_start = probe.rindex("if (", 0, error_end)
error = probe[error_start:error_end]

test = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
struct msm_bus_scale_pdata { int unused; };
struct platform_device { int unused; };
struct timer { void (*function)(unsigned long); };
static struct {
    bool support_bus_scaling, timer_running;
    struct timer bw_scale_down_timer;
    int bw_inactive_req_ws;
    uint32_t qsee_perf_client;
} qseecom;
static struct msm_bus_scale_pdata pdata;
static int parses, registrations, timers, works, errors;
static uint32_t client_result;
static void *msm_bus_cl_get_pdata(struct platform_device *pdev) {
    parses++; return &pdata;
}
static uint32_t msm_bus_scale_register_client(struct msm_bus_scale_pdata *p) {
    assert(p == &pdata); registrations++; return client_result;
}
static void init_timer(struct timer *timer) { timers++; }
static void qseecom_bw_inactive_req_work(void *work) {}
static void qseecom_scale_bus_bandwidth_timer_callback(unsigned long data) {}
#define INIT_WORK(work, callback) ((void)(callback), works++)
#define pr_err(...) errors++
static void setup_bus(struct platform_device *pdev) {
    struct msm_bus_scale_pdata *qseecom_platform_support = NULL;
''' + "\n".join((parse, register, error)) + r'''
}
int main(void) {
    struct platform_device device;
    setup_bus(&device);
    assert(!parses && !registrations && !timers && !works && !errors);
    qseecom.support_bus_scaling = true;
    client_result = 1;
    setup_bus(&device);
    assert(parses == 1 && registrations == 1 && timers == 1 && works == 1);
    assert(qseecom.qsee_perf_client == 1 && !errors);
    client_result = 0;
    setup_bus(&device);
    assert(parses == 2 && registrations == 2 && timers == 2 && works == 2);
    assert(!qseecom.qsee_perf_client && errors == 1);
    puts("QSEECOM bus setup checks passed");
}
'''

with tempfile.TemporaryDirectory(prefix="courbet-qseecom-") as directory:
    path = Path(directory)
    (path / "test.c").write_text(test)
    compiler = shlex.split(os.environ.get("HOSTCC", "cc"))
    subprocess.run(compiler + ["-std=c99", "-Wall", "-Wextra", "-Werror",
                              "-Wno-unused-parameter", str(path / "test.c"),
                              "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True)
