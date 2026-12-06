// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2021 XiaoMi, Inc. */

#define pr_fmt(fmt) "dsi-panel-mi: " fmt

#include <linux/jiffies.h>
#include <video/mipi_display.h>

#include "dsi_display.h"
#include "dsi_panel.h"
#include "dsi_panel_mi.h"

/* Callers serialize panel commands with panel_lock and enable DSI clocks. */
static void dsi_panel_mi_schedule_dimming(struct dsi_panel *panel)
{
	if (panel->mi_cfg.panel_on_dimming_delay)
		mod_delayed_work(system_wq, &panel->mi_cfg.dimming_work,
			msecs_to_jiffies(panel->mi_cfg.panel_on_dimming_delay));
}

static void dsi_panel_mi_dimming_work(struct work_struct *work)
{
	struct dsi_panel *panel = container_of(to_delayed_work(work),
		struct dsi_panel, mi_cfg.dimming_work);
	struct dsi_display *display;
	int rc, clk_rc;

	mutex_lock(&panel->panel_lock);
	if (!panel->host || !panel->panel_initialized ||
			!panel->mi_cfg.last_bl_level || panel->doze_enabled ||
			panel->mi_cfg.hbm_enabled)
		goto exit;

	display = container_of(panel->host, struct dsi_display, host);
	rc = dsi_display_clk_ctrl(display->dsi_clk_handle,
			DSI_CORE_CLK, DSI_CLK_ON);
	if (rc)
		goto exit;

	rc = dsi_panel_mi_tx_cmd_set(panel, DSI_CMD_SET_DISP_DIMMINGON);
	clk_rc = dsi_display_clk_ctrl(display->dsi_clk_handle,
			DSI_CORE_CLK, DSI_CLK_OFF);
	if (rc || clk_rc)
		pr_err("failed to enable panel dimming: %d/%d\n", rc, clk_rc);
exit:
	mutex_unlock(&panel->panel_lock);
}

void dsi_panel_mi_init(struct dsi_panel *panel)
{
	struct dsi_parser_utils *utils = &panel->utils;
	struct dsi_panel_mi_cfg *mi = &panel->mi_cfg;

	INIT_DELAYED_WORK(&mi->dimming_work, dsi_panel_mi_dimming_work);
	mi->enabled = utils->read_bool(utils->data, "qcom,dispparam-enabled");
	mi->xiaomi_k9a_36_flag = utils->read_bool(utils->data,
			"qcom,mdss-dsi-bl-xiaomi-k9a-36-flag");
	mi->f4_51_ctrl_flag = utils->read_bool(utils->data,
			"qcom,dispparam-f4-51-ctrl-flag");
	utils->read_u32(utils->data, "qcom,mdss-dsi-panel-hbm-off-51-index",
			&mi->hbm_off_51_index);
	utils->read_u32(utils->data, "qcom,mdss-panel-on-dimming-delay",
			&mi->panel_on_dimming_delay);
}

void dsi_panel_mi_deinit(struct dsi_panel *panel)
{
	cancel_delayed_work_sync(&panel->mi_cfg.dimming_work);
}

int dsi_panel_mi_set_backlight(struct dsi_panel *panel, u32 level)
{
	struct dsi_panel_mi_cfg *mi = &panel->mi_cfg;
	u32 previous = mi->last_bl_level;
	int rc;

	if (level > 0xffff)
		return -EINVAL;

	/* Cache normal brightness while HBM or AOD owns register 0x51. */
	mi->last_bl_level = level;
	if (panel->doze_enabled || mi->hbm_enabled)
		return 0;

	if (!level) {
		cancel_delayed_work(&mi->dimming_work);
		rc = dsi_panel_mi_tx_cmd_set(panel, DSI_CMD_SET_DISP_DIMMINGOFF);
		if (rc)
			return rc;
	}

	rc = dsi_panel_mi_update_backlight(panel, level);
	if (!rc && !previous && level)
		dsi_panel_mi_schedule_dimming(panel);
	return rc;
}

static int dsi_panel_mi_hbm_off_brightness(struct dsi_panel *panel)
{
	struct dsi_panel_mi_cfg *mi = &panel->mi_cfg;
	struct dsi_panel_cmd_set *set;
	struct mipi_dsi_msg *msg;
	u8 *payload;
	u32 level = mi->last_bl_level;

	if (!mi->f4_51_ctrl_flag)
		return 0;
	if (!panel->cur_mode || !panel->cur_mode->priv_info)
		return -EINVAL;

	set = &panel->cur_mode->priv_info->cmd_sets[DSI_CMD_SET_DISP_HBM_OFF];
	if (!set->count)
		return 0;
	if (!set->cmds || mi->hbm_off_51_index >= set->count)
		return -EINVAL;

	msg = &set->cmds[mi->hbm_off_51_index].msg;
	if (!msg->tx_buf || msg->tx_len < 3)
		return -EINVAL;
	payload = (u8 *)msg->tx_buf;
	if (payload[0] != MIPI_DCS_SET_DISPLAY_BRIGHTNESS)
		return -EINVAL;

	payload[1] = (level >> 8) & 0x7;
	payload[2] = level & 0xff;
	return 0;
}

int dsi_panel_mi_set_hbm(struct dsi_panel *panel, bool enable)
{
	struct dsi_panel_mi_cfg *mi = &panel->mi_cfg;
	bool active = enable && !mi->thermal_hbm_disabled &&
			!panel->doze_enabled;
	int rc;

	if (!panel->panel_initialized)
		return 0;
	if (active == mi->hbm_enabled)
		return 0;

	if (!active) {
		rc = dsi_panel_mi_hbm_off_brightness(panel);
		if (rc)
			return rc;
	}

	rc = dsi_panel_mi_tx_cmd_set(panel, active ? DSI_CMD_SET_DISP_HBM_ON :
			DSI_CMD_SET_DISP_HBM_OFF);
	if (rc)
		return rc;
	mi->hbm_enabled = active;

	if (!active && !panel->doze_enabled) {
		rc = dsi_panel_mi_update_backlight(panel, mi->last_bl_level);
		if (!rc && mi->last_bl_level)
			dsi_panel_mi_schedule_dimming(panel);
	}
	return rc;
}

int dsi_panel_mi_set_doze(struct dsi_panel *panel, bool enable)
{
	struct dsi_panel_mi_cfg *mi = &panel->mi_cfg;
	enum dsi_cmd_set_type type;
	int rc;

	if (enable) {
		type = panel->doze_mode == DSI_DOZE_HBM ?
			DSI_CMD_SET_DOZE_HBM : DSI_CMD_SET_DOZE_LBM;
		cancel_delayed_work(&mi->dimming_work);
	} else {
		type = DSI_CMD_SET_NOLP;
	}

	if (!panel->panel_initialized)
		return 0;
	rc = dsi_panel_mi_tx_cmd_set(panel, type);
	if (rc)
		return rc;
	/* The K9A NOLP sequence selects 60 Hz; restore the active 60/90 Hz mode. */
	if (!enable) {
		rc = dsi_panel_mi_tx_cmd_set(panel, DSI_CMD_SET_TIMING_SWITCH);
		if (rc)
			return rc;
	}
	panel->doze_enabled = enable;
	mi->doze_brightness = enable ? (panel->doze_mode == DSI_DOZE_HBM ?
		DOZE_BRIGHTNESS_HBM : DOZE_BRIGHTNESS_LBM) :
		DOZE_BRIGHTNESS_INVALID;
	mi->hbm_enabled = false;

	if (!enable) {
		rc = dsi_panel_mi_set_hbm(panel, panel->hbm_mode == 1);
		if (!rc && !mi->hbm_enabled)
			rc = dsi_panel_mi_update_backlight(panel, mi->last_bl_level);
		if (!rc && !mi->hbm_enabled && mi->last_bl_level)
			dsi_panel_mi_schedule_dimming(panel);
	}
	return rc;
}

int dsi_panel_mi_set_doze_brightness(struct dsi_panel *panel, u32 brightness)
{
	struct dsi_panel_mi_cfg *mi = &panel->mi_cfg;

	if (brightness > DOZE_BRIGHTNESS_TO_NORMAL)
		return -EINVAL;
	if (brightness == DOZE_BRIGHTNESS_TO_NORMAL) {
		if (panel->doze_enabled)
			return dsi_panel_mi_set_doze(panel, false);
		mi->doze_brightness = DOZE_BRIGHTNESS_INVALID;
		return 0;
	}

	mi->doze_brightness = brightness;
	if (brightness == DOZE_BRIGHTNESS_INVALID)
		return 0;
	panel->doze_mode = brightness == DOZE_BRIGHTNESS_HBM ?
		DSI_DOZE_HBM : DSI_DOZE_LPM;
	if (panel->doze_enabled)
		return dsi_panel_mi_set_doze(panel, true);
	return 0;
}

/* Each nibble is an independent DisplayFeature operation. */
int dsi_panel_mi_disp_param(struct dsi_panel *panel, u32 param)
{
	static const struct {
		u32 param;
		enum dsi_cmd_set_type type;
	} commands[] = {
		{ DISPPARAM_WARM, DSI_CMD_SET_DISP_WARM },
		{ DISPPARAM_DEFAULT, DSI_CMD_SET_DISP_DEFAULT },
		{ DISPPARAM_COLD, DSI_CMD_SET_DISP_COLD },
		{ DISPPARAM_PAPERMODE8, DSI_CMD_SET_DISP_PAPER },
		{ DISPPARAM_PAPERMODE1, DSI_CMD_SET_DISP_PAPER1 },
		{ DISPPARAM_PAPERMODE2, DSI_CMD_SET_DISP_PAPER2 },
		{ DISPPARAM_PAPERMODE3, DSI_CMD_SET_DISP_PAPER3 },
		{ DISPPARAM_PAPERMODE4, DSI_CMD_SET_DISP_PAPER4 },
		{ DISPPARAM_PAPERMODE5, DSI_CMD_SET_DISP_PAPER5 },
		{ DISPPARAM_PAPERMODE6, DSI_CMD_SET_DISP_PAPER6 },
		{ DISPPARAM_PAPERMODE7, DSI_CMD_SET_DISP_PAPER7 },
		{ DISPPARAM_CE_ON, DSI_CMD_SET_DISP_CEON },
		{ DISPPARAM_CE_OFF, DSI_CMD_SET_DISP_CEOFF },
		{ DISPPARAM_CABCUI_ON, DSI_CMD_SET_DISP_CABCUION },
		{ DISPPARAM_CABCSTILL_ON, DSI_CMD_SET_DISP_CABCSTILLON },
		{ DISPPARAM_CABCMOVIE_ON, DSI_CMD_SET_DISP_CABCMOVIEON },
		{ DISPPARAM_CABC_OFF, DSI_CMD_SET_DISP_CABCOFF },
		{ DISPPARAM_SKIN_CE_CABCUI_ON, DSI_CMD_SET_DISP_SKINCE_CABCUION },
		{ DISPPARAM_SKIN_CE_CABCSTILL_ON, DSI_CMD_SET_DISP_SKINCE_CABCSTILLON },
		{ DISPPARAM_SKIN_CE_CABCMOVIE_ON, DSI_CMD_SET_DISP_SKINCE_CABCMOVIEON },
		{ DISPPARAM_SKIN_CE_CABC_OFF, DSI_CMD_SET_DISP_SKINCE_CABCOFF },
		{ DISPPARAM_DIMMING_OFF, DSI_CMD_SET_DISP_DIMMINGOFF },
		{ DISPPARAM_DIMMING, DSI_CMD_SET_DISP_DIMMINGON },
		{ DISPPARAM_ACL_L1, DSI_CMD_SET_DISP_ACL_L1 },
		{ DISPPARAM_ACL_L2, DSI_CMD_SET_DISP_ACL_L2 },
		{ DISPPARAM_ACL_L3, DSI_CMD_SET_DISP_ACL_L3 },
		{ DISPPARAM_ACL_OFF, DSI_CMD_SET_DISP_ACL_OFF },
		{ DISPPARAM_NORMALMODE1, DSI_CMD_SET_DISP_NORMAL1 },
		{ DISPPARAM_P3, DSI_CMD_SET_DISP_CRC_DCIP3 },
		{ DISPPARAM_SRGB, DSI_CMD_SET_DISP_SRGB },
		{ DISPPARAM_CRC_OFF, DSI_CMD_SET_DISP_CRC_OFF },
		{ DISPPARAM_FLAT_MODE_ON, DSI_CMD_SET_DISP_FLAT_MODE_ON },
		{ DISPPARAM_FLAT_MODE_OFF, DSI_CMD_SET_DISP_FLAT_MODE_OFF },
	};
	u32 mask, value;
	int i, rc;

	if (!panel->mi_cfg.enabled)
		return -EOPNOTSUPP;
	if (!panel->panel_initialized || !panel->cur_mode)
		return -EAGAIN;

	for (i = 0; i < ARRAY_SIZE(commands); i++) {
		value = commands[i].param;
		mask = 0xf;
		while (!(value & mask))
			mask <<= 4;
		if ((param & mask) != value)
			continue;
		if (value == DISPPARAM_DIMMING &&
				(panel->doze_enabled || panel->mi_cfg.hbm_enabled))
			continue;
		rc = dsi_panel_mi_tx_cmd_set(panel, commands[i].type);
		if (rc)
			return rc;
	}

	value = param & 0xf0000;
	if (value == DISPPARAM_HBM_ON || value == DISPPARAM_HBM_OFF) {
		panel->hbm_mode = value == DISPPARAM_HBM_ON;
		rc = dsi_panel_mi_set_hbm(panel, panel->hbm_mode);
		if (rc)
			return rc;
	}

	switch (param & 0xf00000) {
	case DISPPARAM_DOZE_BRIGHTNESS_HBM:
		return dsi_panel_mi_set_doze_brightness(panel, DOZE_BRIGHTNESS_HBM);
	case DISPPARAM_DOZE_BRIGHTNESS_LBM:
		return dsi_panel_mi_set_doze_brightness(panel, DOZE_BRIGHTNESS_LBM);
	case DISPPARAM_DOZE_OFF:
		return dsi_panel_mi_set_doze_brightness(panel,
				DOZE_BRIGHTNESS_TO_NORMAL);
	case DISPPARAM_HBM_BACKLIGHT_RESEND:
		return dsi_panel_mi_set_backlight(panel, panel->mi_cfg.last_bl_level);
	default:
		return 0;
	}
}
