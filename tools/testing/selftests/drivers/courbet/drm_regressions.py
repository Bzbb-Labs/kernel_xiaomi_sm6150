#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Run display fallback and handoff code with simulated hardware state."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[5]


def block(path, marker):
    text = (ROOT / path).read_text()
    start = text.index(marker)
    opening = text.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


scaler = block("drivers/gpu/drm/msm/sde/sde_hw_sspp.c",
               "if (test_bit(SDE_SSPP_SCALER_QSEED3, &features)")
pll = block("drivers/clk/qcom/mdss/mdss-dsi-pll-10nm.c",
            "static unsigned long vco_10nm_recalc_rate(")
fps = block("drivers/gpu/drm/msm/dsi-staging/dsi_display.c",
            "ssize_t dsi_display_dynamic_fps_read(")
kms = block("drivers/gpu/drm/msm/sde/sde_kms.c",
            "static int sde_kms_hw_init(struct msm_kms *kms)\n{")
nrt = kms[kms.index("\tsde_kms->vbif[VBIF_NRT] = NULL;"):
          kms.index("\tsde_kms->reg_dma = msm_ioremap(")]
sid = kms[kms.index("\tsde_kms->sid = NULL;"):
          kms.index("\tsde_kms->core_client = sde_power_client_create(")]

source = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#define BIT(n) (1UL << (n))
#define pr_err(...) ((void)0)
#define pr_debug(...) ((void)0)
#define SDE_DEBUG(...) ((void)0)
#define SDE_ERROR(...) ((void)0)
#define SDE_SSPP_SCALER_QSEED3 1
#define SDE_SSPP_SCALER_QSEED3LITE 2
static bool test_bit(int n, unsigned long *value) { return *value & BIT(n); }
static void _sde_hw_sspp_setup_scaler3(void) {}
static void _sde_hw_sspp_get_scaler3_ver(void) {}
static void reg_dmav1_setup_scaler3lite_lut(void) {}
static void reg_dmav1_setup_scaler3_lut(void) {}
static void reg_dmav1_setup_vig_qseed3(void) {}
struct sde_hw_pipe {
    bool catalog;
    int idx;
    struct { void (*setup_scaler)(void), (*get_scaler_ver)(void),
                  (*setup_scaler_lut)(void); } ops;
};
static bool is_qseed3_rev_qseed3lite(bool catalog) { return catalog; }
static int dma_calls, dma_result;
static int reg_dmav1_init_sspp_op_v4(int feature, int idx) {
    assert(feature == SDE_SSPP_SCALER_QSEED3 && idx == 1);
    dma_calls++;
    return dma_result;
}
static void setup_scaler(struct sde_hw_pipe *c, unsigned long features) {
    int ret;
''' + scaler + r'''
}
struct mdss_pll_resources {
    int index; unsigned long vco_current_rate;
    bool handoff_resources; uint32_t *phy_base;
};
struct clk_hw { int unused; };
struct dsi_pll_vco_clk { struct clk_hw hw; struct mdss_pll_resources *priv; };
#define to_vco_clk_hw(hw) ((struct dsi_pll_vco_clk *)(hw))
#define PHY_CMN_PLL_CNTRL 0
#define MDSS_PLL_REG_R(base, offset) ((base)[offset])
static int resource_error, resource_enables, resource_disables;
static int lock_calls, lock_result;
static int mdss_pll_resource_enable(struct mdss_pll_resources *p, bool on) {
    if (on) resource_enables++; else resource_disables++;
    return on ? resource_error : 0;
}
static int dsi_pll_10nm_lock_status(struct mdss_pll_resources *p) {
    lock_calls++;
    return lock_result;
}
''' + pll + r'''
#define PAGE_SIZE 4096
#define DRM_MODE_CONNECTOR_DSI 16
struct dsi_display_mode { struct { int refresh_rate; } timing; };
struct dsi_panel { struct dsi_display_mode *cur_mode; };
struct dsi_display { struct dsi_panel *panel; int display_lock; };
struct drm_connector {
    int connector_type; void *encoder; struct dsi_display *display;
};
#define sde_connector_get_display(c) ((c)->display)
static void mutex_lock(int *lock) { assert(!*lock); *lock = 1; }
static void mutex_unlock(int *lock) { assert(*lock); *lock = 0; }
''' + fps + r'''
#define IORESOURCE_MEM 0
#define VBIF_NRT 0
#define IS_ERR_OR_NULL(p) (!(p) || (p) == (void *)-ENOMEM)
static bool resource_present, mapping_fails;
static int mapping_calls, size_calls, debug_calls;
static void *platform_get_resource_byname(void *p, int kind, const char *name) {
    return resource_present ? (void *)0x1000 : NULL;
}
static void *msm_ioremap(void *p, const char *name, const char *debug) {
    assert(resource_present);
    mapping_calls++;
    return mapping_fails ? (void *)-ENOMEM : (void *)0x1000;
}
static unsigned long msm_iomap_size(void *p, const char *name) {
    size_calls++; return 256;
}
static int sde_dbg_reg_register_base(const char *name, void *p, unsigned long size) {
    assert(p == (void *)0x1000 && size == 256);
    debug_calls++; return 0;
}
struct sde_kms { void *vbif[1], *sid; unsigned long vbif_len[1], sid_len; };
static void map_optional(struct sde_kms *sde_kms) {
    void *platformdev = NULL;
    int rc;
''' + nrt + sid + r'''
}
int main(void) {
    struct sde_hw_pipe pipe = {.catalog = true, .idx = 1};
    unsigned long features = BIT(SDE_SSPP_SCALER_QSEED3LITE);
    setup_scaler(&pipe, features);
    assert(!dma_calls && pipe.ops.setup_scaler == _sde_hw_sspp_setup_scaler3);
    assert(pipe.ops.setup_scaler_lut == reg_dmav1_setup_scaler3lite_lut);
    pipe.catalog = false;
    features = BIT(SDE_SSPP_SCALER_QSEED3);
    dma_result = -ENOTSUP;
    setup_scaler(&pipe, features);
    assert(dma_calls == 1 && pipe.ops.setup_scaler == _sde_hw_sspp_setup_scaler3);
    assert(pipe.ops.setup_scaler_lut == reg_dmav1_setup_scaler3_lut);
    dma_result = 0;
    setup_scaler(&pipe, features);
    assert(dma_calls == 2 && pipe.ops.setup_scaler == reg_dmav1_setup_vig_qseed3);

    uint32_t control = 0;
    struct mdss_pll_resources pll = {.phy_base = &control};
    struct dsi_pll_vco_clk vco = {.priv = &pll};
    assert(!vco_10nm_recalc_rate(&vco.hw, 0));
    assert(!lock_calls && !pll.handoff_resources);
    assert(resource_enables == 1 && resource_disables == 1);
    control = BIT(0);
    lock_result = -ETIMEDOUT;
    assert(!vco_10nm_recalc_rate(&vco.hw, 0));
    assert(lock_calls == 1 && !pll.handoff_resources);
    lock_result = 0;
    assert(!vco_10nm_recalc_rate(&vco.hw, 0));
    assert(lock_calls == 2 && pll.handoff_resources);
    assert(resource_enables == 3 && resource_disables == 3);
    pll.vco_current_rate = 100;
    assert(vco_10nm_recalc_rate(&vco.hw, 0) == 100);
    assert(resource_enables == 3 && lock_calls == 2);
    pll.vco_current_rate = 0;
    resource_error = -EIO;
    assert(!vco_10nm_recalc_rate(&vco.hw, 0));
    assert(resource_enables == 4 && resource_disables == 3 && lock_calls == 2);

    struct dsi_display_mode mode = {.timing.refresh_rate = 90};
    struct dsi_panel panel = {.cur_mode = &mode};
    struct dsi_display display = {.panel = &panel};
    struct drm_connector connector = {.connector_type = DRM_MODE_CONNECTOR_DSI,
                                     .display = &display};
    char buffer[PAGE_SIZE];
    assert(dsi_display_dynamic_fps_read(&connector, buffer) == 3);
    assert(!strcmp(buffer, "90\n") && !display.display_lock);
    panel.cur_mode = NULL;
    assert(dsi_display_dynamic_fps_read(&connector, buffer) == 5);
    assert(!strcmp(buffer, "null\n") && !display.display_lock);
    assert(dsi_display_dynamic_fps_read(NULL, buffer) == -EINVAL);
    assert(dsi_display_dynamic_fps_read(&connector, NULL) == -EINVAL);
    connector.connector_type = 0;
    assert(dsi_display_dynamic_fps_read(&connector, buffer) == -EINVAL);
    connector.connector_type = DRM_MODE_CONNECTOR_DSI;
    connector.display = NULL;
    assert(dsi_display_dynamic_fps_read(&connector, buffer) == -EINVAL);

    struct sde_kms kms = {0};
    map_optional(&kms);
    assert(!mapping_calls && !size_calls && !debug_calls && !kms.sid && !kms.vbif[0]);
    resource_present = true;
    mapping_fails = true;
    map_optional(&kms);
    assert(mapping_calls == 2 && !size_calls && !debug_calls && !kms.sid && !kms.vbif[0]);
    mapping_fails = false;
    map_optional(&kms);
    assert(mapping_calls == 4 && size_calls == 2 && debug_calls == 2);
    assert(kms.sid == (void *)0x1000 && kms.vbif[0] == (void *)0x1000);
    puts("Display regression checks passed");
}
'''

with tempfile.TemporaryDirectory(prefix="courbet-drm-") as directory:
    source_path = Path(directory) / "regressions.c"
    binary_path = Path(directory) / "regressions"
    source_path.write_text(source)
    compiler = shlex.split(os.environ.get("HOSTCC", "cc"))
    subprocess.run(compiler + ["-std=c99", "-Wall", "-Wextra", "-Werror",
                              "-Wno-unused-parameter", str(source_path),
                              "-o", str(binary_path)], check=True)
    subprocess.run([str(binary_path)], check=True)
