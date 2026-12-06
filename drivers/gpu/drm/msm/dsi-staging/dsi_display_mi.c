// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2021 XiaoMi, Inc. */

#include <linux/init.h>
#include <linux/slab.h>
#include <linux/sysfs.h>

#include "dsi_display.h"
#include "dsi_panel_mi.h"
#include "sde_connector.h"

enum mi_display_request {
	MI_REQUEST_DISP_PARAM,
	MI_REQUEST_DOZE,
	MI_REQUEST_THERMAL_HBM,
};

static struct dsi_display *dsi_display_mi_from_dev(struct device *dev)
{
	struct drm_connector *connector = dev_get_drvdata(dev);
	struct sde_connector *c_conn;

	if (!connector || connector->connector_type != DRM_MODE_CONNECTOR_DSI)
		return NULL;
	c_conn = to_sde_connector(connector);
	return c_conn->display;
}

static int dsi_display_mi_apply(struct dsi_display *display,
		enum mi_display_request request, u32 value)
{
	struct dsi_panel *panel;
	int rc = 0, clk_rc;

	if (!display || !display->panel)
		return -ENODEV;
	panel = display->panel;

	mutex_lock(&display->display_lock);
	mutex_lock(&panel->panel_lock);
	if (!panel->mi_cfg.enabled) {
		rc = -EOPNOTSUPP;
		goto exit;
	}

	if (request == MI_REQUEST_THERMAL_HBM)
		panel->mi_cfg.thermal_hbm_disabled = value;

	if (!panel->panel_initialized) {
		if (request == MI_REQUEST_DOZE)
			rc = dsi_panel_mi_set_doze_brightness(panel, value);
		else if (request == MI_REQUEST_DISP_PARAM) {
			if (value == DISPPARAM_HBM_ON || value == DISPPARAM_HBM_OFF)
				panel->hbm_mode = value == DISPPARAM_HBM_ON;
			else
				rc = -EAGAIN;
		}
		goto exit;
	}

	if (atomic_read(&panel->esd_recovery_pending)) {
		rc = -EAGAIN;
		goto exit;
	}
	rc = dsi_display_clk_ctrl(display->dsi_clk_handle,
			DSI_CORE_CLK, DSI_CLK_ON);
	if (rc)
		goto exit;

	switch (request) {
	case MI_REQUEST_DISP_PARAM:
		rc = dsi_panel_mi_disp_param(panel, value);
		break;
	case MI_REQUEST_DOZE:
		rc = dsi_panel_mi_set_doze_brightness(panel, value);
		break;
	case MI_REQUEST_THERMAL_HBM:
		rc = dsi_panel_mi_set_hbm(panel, panel->hbm_mode == 1);
		break;
	}

	clk_rc = dsi_display_clk_ctrl(display->dsi_clk_handle,
			DSI_CORE_CLK, DSI_CLK_OFF);
	if (!rc)
		rc = clk_rc;
exit:
	mutex_unlock(&panel->panel_lock);
	mutex_unlock(&display->display_lock);
	return rc;
}

int dsi_display_mi_set_disp_param(struct dsi_display *display, u32 param)
{
	return dsi_display_mi_apply(display, MI_REQUEST_DISP_PARAM, param);
}

static ssize_t disp_param_store(struct device *dev,
		struct device_attribute *attr, const char *buf, size_t count)
{
	struct dsi_display *display = dsi_display_mi_from_dev(dev);
	u32 param;
	int rc;

	rc = kstrtou32(buf, 0, &param);
	if (rc)
		return rc;
	rc = dsi_display_mi_set_disp_param(display, param);
	return rc ? rc : count;
}

static ssize_t disp_param_show(struct device *dev,
		struct device_attribute *attr, char *buf)
{
	/* Courbet's white point is supplied by the bootloader via wp_info. */
	return 0;
}

static ssize_t doze_brightness_show(struct device *dev,
		struct device_attribute *attr, char *buf)
{
	struct dsi_display *display = dsi_display_mi_from_dev(dev);
	u32 brightness;

	if (!display || !display->panel)
		return -ENODEV;
	mutex_lock(&display->panel->panel_lock);
	brightness = display->panel->mi_cfg.doze_brightness;
	mutex_unlock(&display->panel->panel_lock);
	return scnprintf(buf, PAGE_SIZE, "%u\n", brightness);
}

static ssize_t doze_backlight_show(struct device *dev,
		struct device_attribute *attr, char *buf)
{
	return doze_brightness_show(dev, attr, buf);
}

static ssize_t doze_backlight_store(struct device *dev,
		struct device_attribute *attr, const char *buf, size_t count)
{
	struct dsi_display *display = dsi_display_mi_from_dev(dev);
	u32 brightness;
	int rc;

	rc = kstrtou32(buf, 0, &brightness);
	if (rc)
		return rc;
	if (brightness > DOZE_BRIGHTNESS_TO_NORMAL)
		return -EINVAL;
	rc = dsi_display_mi_apply(display, MI_REQUEST_DOZE, brightness);
	return rc ? rc : count;
}

static ssize_t thermal_hbm_disabled_show(struct device *dev,
		struct device_attribute *attr, char *buf)
{
	struct dsi_display *display = dsi_display_mi_from_dev(dev);
	bool disabled;

	if (!display || !display->panel)
		return -ENODEV;
	mutex_lock(&display->panel->panel_lock);
	disabled = display->panel->mi_cfg.thermal_hbm_disabled;
	mutex_unlock(&display->panel->panel_lock);
	return scnprintf(buf, PAGE_SIZE, "%u\n", disabled);
}

static ssize_t thermal_hbm_disabled_store(struct device *dev,
		struct device_attribute *attr, const char *buf, size_t count)
{
	struct dsi_display *display = dsi_display_mi_from_dev(dev);
	bool disabled;
	int rc;

	rc = kstrtobool(buf, &disabled);
	if (rc)
		return rc;
	rc = dsi_display_mi_apply(display, MI_REQUEST_THERMAL_HBM, disabled);
	return rc ? rc : count;
}

static ssize_t dynamic_fps_show(struct device *dev,
		struct device_attribute *attr, char *buf)
{
	struct dsi_display *display = dsi_display_mi_from_dev(dev);
	struct dsi_display_mode *mode;
	ssize_t rc;

	if (!display || !display->panel)
		return -ENODEV;
	mutex_lock(&display->display_lock);
	mode = display->panel->cur_mode;
	if (mode)
		rc = scnprintf(buf, PAGE_SIZE, "%u\n", mode->timing.refresh_rate);
	else
		rc = scnprintf(buf, PAGE_SIZE, "null\n");
	mutex_unlock(&display->display_lock);
	return rc;
}

static char oled_wp[20];

static int __init dsi_display_mi_oled_wp_setup(char *str)
{
	strscpy(oled_wp, str, sizeof(oled_wp));
	return 1;
}
__setup("androidboot.oled_wp=", dsi_display_mi_oled_wp_setup);

static ssize_t wp_info_show(struct device *dev,
		struct device_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%s\n", oled_wp);
}

static DEVICE_ATTR_RW(disp_param);
static DEVICE_ATTR_RO(doze_brightness);
static DEVICE_ATTR_RW(doze_backlight);
static DEVICE_ATTR_RW(thermal_hbm_disabled);
static DEVICE_ATTR_RO(dynamic_fps);
static DEVICE_ATTR_RO(wp_info);

static struct attribute *dsi_display_mi_attrs[] = {
	&dev_attr_disp_param.attr,
	&dev_attr_doze_brightness.attr,
	&dev_attr_doze_backlight.attr,
	&dev_attr_thermal_hbm_disabled.attr,
	&dev_attr_dynamic_fps.attr,
	&dev_attr_wp_info.attr,
	NULL,
};

static const struct attribute_group dsi_display_mi_attr_group = {
	.attrs = dsi_display_mi_attrs,
};

int dsi_display_mi_sysfs_init(struct drm_connector *connector)
{
	struct dsi_display *display;

	if (connector->connector_type != DRM_MODE_CONNECTOR_DSI)
		return 0;
	display = sde_connector_get_display(connector);
	if (!display || !display->panel || !display->panel->mi_cfg.enabled)
		return 0;
	return sysfs_create_group(&connector->kdev->kobj,
			&dsi_display_mi_attr_group);
}

void dsi_display_mi_sysfs_deinit(struct drm_connector *connector)
{
	struct dsi_display *display;

	if (connector->connector_type != DRM_MODE_CONNECTOR_DSI)
		return;
	display = sde_connector_get_display(connector);
	if (!display || !display->panel || !display->panel->mi_cfg.enabled)
		return;
	sysfs_remove_group(&connector->kdev->kobj, &dsi_display_mi_attr_group);
}
