/* SPDX-License-Identifier: GPL-2.0 */
/* Copyright (C) 2021 XiaoMi, Inc. */
#ifndef _DSI_PANEL_MI_H_
#define _DSI_PANEL_MI_H_

#include <linux/types.h>
#include <linux/workqueue.h>

struct dsi_panel;
struct dsi_display;
struct drm_connector;
struct dsi_panel_cmd_set;
struct dsi_read_config;

/* DisplayFeature command values from Xiaomi's courbet-r-oss release. */
enum mi_disp_param {
	DISPPARAM_WARM = 0x1,
	DISPPARAM_DEFAULT = 0x2,
	DISPPARAM_COLD = 0x3,
	DISPPARAM_PAPERMODE8 = 0x5,
	DISPPARAM_PAPERMODE1 = 0x6,
	DISPPARAM_PAPERMODE2 = 0x7,
	DISPPARAM_PAPERMODE3 = 0x8,
	DISPPARAM_PAPERMODE4 = 0x9,
	DISPPARAM_PAPERMODE5 = 0xa,
	DISPPARAM_PAPERMODE6 = 0xb,
	DISPPARAM_PAPERMODE7 = 0xc,
	DISPPARAM_CE_ON = 0x10,
	DISPPARAM_CE_OFF = 0xf0,
	DISPPARAM_CABCUI_ON = 0x100,
	DISPPARAM_CABCSTILL_ON = 0x200,
	DISPPARAM_CABCMOVIE_ON = 0x300,
	DISPPARAM_CABC_OFF = 0x400,
	DISPPARAM_SKIN_CE_CABCUI_ON = 0x500,
	DISPPARAM_SKIN_CE_CABCSTILL_ON = 0x600,
	DISPPARAM_SKIN_CE_CABCMOVIE_ON = 0x700,
	DISPPARAM_SKIN_CE_CABC_OFF = 0x800,
	DISPPARAM_DIMMING_OFF = 0xe00,
	DISPPARAM_DIMMING = 0xf00,
	DISPPARAM_ACL_L1 = 0x1000,
	DISPPARAM_ACL_L2 = 0x2000,
	DISPPARAM_ACL_L3 = 0x3000,
	DISPPARAM_ACL_OFF = 0xf000,
	DISPPARAM_HBM_ON = 0x10000,
	DISPPARAM_HBM_OFF = 0xf0000,
	DISPPARAM_NORMALMODE1 = 0x100000,
	DISPPARAM_P3 = 0x200000,
	DISPPARAM_SRGB = 0x300000,
	DISPPARAM_DOZE_BRIGHTNESS_HBM = 0x600000,
	DISPPARAM_DOZE_BRIGHTNESS_LBM = 0x700000,
	DISPPARAM_DOZE_OFF = 0x800000,
	DISPPARAM_HBM_BACKLIGHT_RESEND = 0xa00000,
	DISPPARAM_CRC_OFF = 0xf00000,
	DISPPARAM_FLAT_MODE_ON = 0x5000000,
	DISPPARAM_FLAT_MODE_OFF = 0x6000000,
};

enum mi_doze_brightness {
	DOZE_BRIGHTNESS_INVALID = 0,
	DOZE_BRIGHTNESS_HBM,
	DOZE_BRIGHTNESS_LBM,
	DOZE_BRIGHTNESS_TO_NORMAL,
};

struct dsi_panel_mi_cfg {
	struct delayed_work dimming_work;
	bool enabled;
	bool xiaomi_k9a_36_flag;
	bool f4_51_ctrl_flag;
	bool hbm_enabled;
	bool thermal_hbm_disabled;
	u32 hbm_off_51_index;
	u32 panel_on_dimming_delay;
	u32 last_bl_level;
	u32 doze_brightness;
	u8 mipi_read_data[64];
	u32 mipi_read_length;
};

void dsi_panel_mi_init(struct dsi_panel *panel);
void dsi_panel_mi_deinit(struct dsi_panel *panel);
int dsi_panel_mi_tx_cmd_set(struct dsi_panel *panel, unsigned int type);
int dsi_panel_mi_write_cmd_set(struct dsi_panel *panel,
		struct dsi_panel_cmd_set *set);
int dsi_panel_mi_update_backlight(struct dsi_panel *panel, u32 level);
int dsi_panel_mi_set_backlight(struct dsi_panel *panel, u32 level);
int dsi_panel_mi_set_hbm(struct dsi_panel *panel, bool enable);
int dsi_panel_mi_set_doze(struct dsi_panel *panel, bool enable);
int dsi_panel_mi_set_doze_brightness(struct dsi_panel *panel, u32 brightness);
int dsi_panel_mi_disp_param(struct dsi_panel *panel, u32 param);
int dsi_display_mi_set_disp_param(struct dsi_display *display, u32 param);
int dsi_display_mi_sysfs_init(struct drm_connector *connector);
void dsi_display_mi_sysfs_deinit(struct drm_connector *connector);
int dsi_display_read_panel(struct dsi_panel *panel,
		struct dsi_read_config *read_config);

#endif /* _DSI_PANEL_MI_H_ */
