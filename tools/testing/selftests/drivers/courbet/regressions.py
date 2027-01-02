#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Run source-extracted driver checks with a native C compiler."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[5]


def function(path, signature):
    source = (ROOT / path).read_text()
    start = source.index(signature)
    brace = source.index('{', start)
    while ';' in source[start:brace]:
        start = source.index(signature, start + len(signature))
        brace = source.index('{', start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


def check(name, source):
    with tempfile.TemporaryDirectory(prefix='courbet-check-') as directory:
        path = Path(directory)
        (path / 'test.c').write_text(source)
        subprocess.run([os.environ.get('CC', 'cc'), '-std=gnu99',
                        '-Wall', '-Wextra', '-Werror',
                        '-Wno-unused-parameter', '-Wno-sign-compare',
                        str(path / 'test.c'), '-o', str(path / 'test')],
                       check=True)
        subprocess.run([str(path / 'test')], check=True)
    print(name + ' passed')


def wifi():
    path = 'drivers/staging/qcacld-3.0/core/sme/src/csr/'
    consumer = function(path + 'csr_api_roam.c',
                        'int8_t csr_get_cfg_max_tx_power(')
    writer = function(path + 'csr_api_scan.c',
                      'static void csr_save_tx_power_to_cfg(struct mac_context *mac,\n')
    support = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define CFG_VALID_CHANNEL_LIST_LEN 4
#define CFG_MAX_TX_POWER_2_4_LEN 24
#define CFG_MAX_TX_POWER_5_LEN 24
#define WLAN_REG_IS_5GHZ_CH_FREQ(f) ((f) >= 5000 && (f) < 5925)
#define WLAN_REG_IS_24GHZ_CH_FREQ(f) ((f) >= 2412 && (f) <= 2484)
#define wlan_reg_is_6ghz_chan_freq(f) ((f) >= 5925 && (f) <= 7125)
#define qdf_mem_copy memcpy
#define qdf_mem_free free
#define QDF_MIN(a, b) ((a) < (b) ? (a) : (b))
#define sme_err(...) ((void)0)
#define LL_ACCESS_NOLOCK 0
#define GET_BASE_ADDR(p, type, member) ((type *)(p))
typedef size_t qdf_size_t;
typedef struct __attribute__((packed)) {
    uint32_t first_freq; uint8_t numChannels; int8_t maxTxPower;
} tSirMacChanInfo;
struct power_table { size_t len; uint8_t data[24]; };
struct wlan_mlme_power {
    struct power_table max_tx_power_24, max_tx_power_5; int8_t max_tx_power;
};
struct mlme_cfg { struct wlan_mlme_power power; };
struct mac_context { struct mlme_cfg *mlme_cfg; void *pdev; };
typedef struct list_elem { struct list_elem *next; } tListElem;
typedef struct { tListElem *head; } tDblLinkList;
struct csr_channel_powerinfo {
    tListElem link; uint32_t first_chan_freq; uint8_t numChannels;
    uint8_t interChannelOffset; int8_t txPower;
};
enum band_info { BAND_2G, BAND_5G };
static void csr_ll_lock(tDblLinkList *p) {}
static void csr_ll_unlock(tDblLinkList *p) {}
static tListElem *csr_ll_peek_head(tDblLinkList *p, int unused)
{ return p->head; }
static tListElem *csr_ll_next(tDblLinkList *p, tListElem *e, int unused)
{ return e->next; }
static void *qdf_mem_malloc(size_t size) { assert(size); return calloc(1, size); }
static int8_t wlan_reg_get_channel_reg_power_for_freq(void *p, uint32_t f)
{ return 17; }
static uint8_t wlan_reg_freq_to_chan(void *p, uint32_t f)
{
    if (f == 2484) return 14;
    if (f >= 2412 && f <= 2472 && (f - 2407) % 5 == 0)
        return (f - 2407) / 5;
    if (f >= 5000 && f < 5925 && f % 5 == 0) return (f - 5000) / 5;
    return 0;
}
'''
    tests = r'''
int main(void)
{
    struct mlme_cfg cfg = { .power.max_tx_power = 20 };
    struct mac_context mac = { .mlme_cfg = &cfg };
    struct power_table *table = &cfg.power.max_tx_power_24;
    tSirMacChanInfo entries[] = {{2412, 11, 18}, {2467, 3, 15}};
    struct csr_channel_powerinfo group = {
        .first_chan_freq = 5180, .numChannels = 4,
        .interChannelOffset = 20, .txPower = 23
    };
    tDblLinkList list = { .head = &group.link };
    assert(csr_get_cfg_max_tx_power(&mac, 2412) == 0);
    memcpy(table->data, entries, sizeof(entries));
    table->len = sizeof(entries);
    assert(csr_get_cfg_max_tx_power(&mac, 2412) == 18);
    assert(csr_get_cfg_max_tx_power(&mac, 2462) == 18);
    assert(csr_get_cfg_max_tx_power(&mac, 2467) == 15);
    assert(csr_get_cfg_max_tx_power(&mac, 2484) == 15);
    assert(csr_get_cfg_max_tx_power(&mac, 2413) == 0);
    table->len = sizeof(entries) - 1;
    assert(csr_get_cfg_max_tx_power(&mac, 2467) == 0);
    table->len = sizeof(table->data) + 1;
    assert(csr_get_cfg_max_tx_power(&mac, 2412) == 0);
    table->len = sizeof(entries[0]);
    entries[0].numChannels = 0;
    memcpy(table->data, entries, sizeof(entries));
    assert(csr_get_cfg_max_tx_power(&mac, 2412) == 0);
    assert(csr_get_cfg_max_tx_power(&mac, 6000) == 17);
    assert(csr_get_cfg_max_tx_power(&mac, 1000) == 0);
    csr_save_tx_power_to_cfg(&mac, &list, BAND_5G);
    assert(cfg.power.max_tx_power_5.len == 24);
    for (unsigned int i = 0; i < 4; i++) {
        assert(csr_get_cfg_max_tx_power(&mac, 5180 + i * 20) == 20);
        assert(csr_get_cfg_max_tx_power(&mac, 5185 + i * 20) == 0);
    }
    group.numChannels = 5;
    csr_save_tx_power_to_cfg(&mac, &list, BAND_5G);
    assert(cfg.power.max_tx_power_5.len == 0);
    group.first_chan_freq = 2412; group.numChannels = 11;
    group.interChannelOffset = 5; group.txPower = 16;
    csr_save_tx_power_to_cfg(&mac, &list, BAND_2G);
    assert(csr_get_cfg_max_tx_power(&mac, 2462) == 16);
    assert(csr_get_cfg_max_tx_power(&mac, 2467) == 0);
    return 0;
}
'''
    check('Wi-Fi power tables', support + consumer + writer + tests)


def power_supply():
    body = function('drivers/power/supply/power_supply_core.c',
                    'static int __power_supply_is_system_supplied(')
    support = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#define POWER_SUPPLY_PROP_SCOPE 63
#define POWER_SUPPLY_PROP_ONLINE 4
#define POWER_SUPPLY_SCOPE_DEVICE 1
#define POWER_SUPPLY_TYPE_BATTERY 1
union power_supply_propval { int intval; };
struct power_supply;
struct power_supply_desc {
    int type; const int *properties; size_t num_properties;
    int (*get_property)(struct power_supply *, int, union power_supply_propval *);
};
struct power_supply { const struct power_supply_desc *desc; };
struct device { struct power_supply *psy; };
#define dev_get_drvdata(dev) ((dev)->psy)
static int scope, online, error, calls;
static int get(struct power_supply *psy, int prop, union power_supply_propval *v)
{
    bool advertised = false;
    for (size_t i = 0; i < psy->desc->num_properties; i++)
        advertised |= psy->desc->properties[i] == prop;
    assert(advertised);
    calls++;
    v->intval = prop == POWER_SUPPLY_PROP_SCOPE ? scope : online;
    return error;
}
'''
    tests = r'''
int main(void)
{
    const int props[] = {POWER_SUPPLY_PROP_ONLINE, POWER_SUPPLY_PROP_SCOPE};
    struct power_supply_desc desc = {.get_property = get, .properties = props};
    struct power_supply psy = {.desc = &desc};
    struct device dev = {.psy = &psy};
    unsigned int count = 0;
    assert(__power_supply_is_system_supplied(&dev, &count) == 0);
    assert(count == 1 && calls == 0);
    desc.num_properties = 1; online = 1; count = calls = 0;
    assert(__power_supply_is_system_supplied(&dev, &count) == 1);
    assert(count == 1 && calls == 1);
    desc.num_properties = 2; scope = POWER_SUPPLY_SCOPE_DEVICE; count = calls = 0;
    assert(__power_supply_is_system_supplied(&dev, &count) == 0);
    assert(count == 0 && calls == 1);
    scope = 0; count = calls = 0;
    assert(__power_supply_is_system_supplied(&dev, &count) == 1);
    assert(count == 1 && calls == 2);
    desc.type = POWER_SUPPLY_TYPE_BATTERY; count = calls = 0;
    assert(__power_supply_is_system_supplied(&dev, &count) == 0);
    assert(count == 1 && calls == 1);
    desc.type = 0; error = -1; count = calls = 0;
    assert(__power_supply_is_system_supplied(&dev, &count) == 0);
    assert(count == 1 && calls == 2);
    desc.properties = props + 1; desc.num_properties = 1;
    scope = 0; error = 0; count = calls = 0;
    assert(__power_supply_is_system_supplied(&dev, &count) == 0);
    assert(count == 1 && calls == 1);
    return 0;
}
'''
    check('System power queries', support + body + tests)


def optional_power_config():
    profile = function('drivers/power/supply/qcom/step-chg-jeita.c',
                       'static int get_step_chg_jeita_setting_from_profile(')
    dynamic = profile[profile.index('\tchip->dynamic_fv_cfg_valid ='):
                      profile.index('\n\tchip->six_pin_battery =')]
    profile = function('drivers/power/supply/qcom/qpnp-qg.c',
                       'static int qg_load_battery_profile(')
    compensation = profile[profile.index('\tif (chip->temp_comp_enable) {'):
                           profile.index('\n\trc = of_property_read_u32_array('
                                         'profile_node, "mi-ffc-current-cfg"')]
    support = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#define BATT_HOT_DECIDEGREE_MAX 600
#define pr_err(...) errors++
struct device_node { int unused; };
static struct device_node node;
static bool property_present;
static int range_calls, range_error, reads, read_error, errors;
struct dynamic_config { int fv_cfg[18]; };
struct chip {
    bool dynamic_fv_cfg_valid, temp_comp_enable;
    struct dynamic_config *dynamic_fv_config;
    int temp_comp_hysteresis, max_temp_comp_value;
};
static void *of_find_property(struct device_node *profile, const char *name,
                              void *length)
{
    assert(profile == &node && !strcmp(name, "qcom,dynamic-fv-ranges"));
    return property_present ? &node : NULL;
}
static int read_range_data_from_node(struct device_node *profile,
    const char *name, int *ranges, int max_temp, unsigned int max_fv)
{
    assert(profile == &node && property_present && ranges);
    assert(!strcmp(name, "qcom,dynamic-fv-ranges"));
    assert(max_temp == BATT_HOT_DECIDEGREE_MAX && max_fv == 4480000);
    range_calls++;
    return range_error;
}
static int of_property_read_u32(struct device_node *profile, const char *name,
                                int *value)
{
    assert(profile == &node);
    reads++;
    if (read_error)
        return read_error;
    *value = !strcmp(name, "qcom,temp-comp-hysteresis") ? 5 : 20;
    return 0;
}
static int load_dynamic(struct chip *chip)
{
    struct device_node *profile_node = &node;
    int rc = 0;
    unsigned int max_fv_uv = 4480000;
''' + dynamic + r'''
    return rc;
}
static void load_compensation(struct chip *chip)
{
    struct device_node *profile_node = &node;
    int rc;
''' + compensation + r'''
}
int main(void)
{
    struct dynamic_config config;
    struct chip chip = {.dynamic_fv_config = &config,
                        .dynamic_fv_cfg_valid = true};
    assert(load_dynamic(&chip) == 0);
    assert(!chip.dynamic_fv_cfg_valid && !range_calls && !errors);
    property_present = true;
    assert(load_dynamic(&chip) == 0);
    assert(chip.dynamic_fv_cfg_valid && range_calls == 1 && !errors);
    range_error = -EINVAL;
    assert(load_dynamic(&chip) == -EINVAL);
    assert(!chip.dynamic_fv_cfg_valid && range_calls == 2 && errors == 1);
    errors = 0;
    chip.temp_comp_hysteresis = chip.max_temp_comp_value = -99;
    load_compensation(&chip);
    assert(!reads && !errors);
    assert(chip.temp_comp_hysteresis == -99 && chip.max_temp_comp_value == -99);
    chip.temp_comp_enable = true;
    load_compensation(&chip);
    assert(reads == 2 && !errors);
    assert(chip.temp_comp_hysteresis == 5 && chip.max_temp_comp_value == 20);
    read_error = -EINVAL;
    load_compensation(&chip);
    assert(reads == 4 && errors == 2);
    assert(chip.temp_comp_hysteresis == -EINVAL);
    assert(chip.max_temp_comp_value == -EINVAL);
    return 0;
}
'''
    check('Optional power configuration', support)


def charge_pump():
    path = 'drivers/power/supply/ti/pd_policy_manager.c'
    secondary = function(path, 'static void usbpd_check_cp_sec_psy(')
    model = function(path, 'static bool usbpd_check_ln8000_chg(')
    support = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#define POWER_SUPPLY_PROP_MODEL_NAME 1
#define pr_err(...) errors++
#define pr_debug(...) do {} while (0)
struct power_supply { int unused; };
static struct power_supply supply;
struct usbpd_pm { struct power_supply *cp_sec_psy, *cp_psy; };
static struct { bool cp_sec_enable; } pm_config;
union power_supply_propval { const char *strval; };
static bool secondary_present, ln8000_is_valid;
static int lookups, reads, read_error, errors;
static const char *model_name;
static struct power_supply *power_supply_get_by_name(const char *name)
{
    assert(!strcmp(name, "bq2597x-slave"));
    lookups++;
    return secondary_present ? &supply : NULL;
}
static int power_supply_get_property(struct power_supply *psy, int prop,
                                    union power_supply_propval *value)
{
    assert(psy == &supply && prop == POWER_SUPPLY_PROP_MODEL_NAME);
    reads++;
    if (read_error)
        return read_error;
    value->strval = model_name;
    return 0;
}
'''
    tests = r'''
int main(void)
{
    struct usbpd_pm pdpm = {.cp_psy = &supply};
    usbpd_check_cp_sec_psy(&pdpm);
    assert(!lookups && !errors && !pdpm.cp_sec_psy);
    pm_config.cp_sec_enable = secondary_present = true;
    usbpd_check_cp_sec_psy(&pdpm);
    assert(lookups == 1 && pdpm.cp_sec_psy == &supply && !errors);
    usbpd_check_cp_sec_psy(&pdpm);
    assert(lookups == 1);
    pdpm.cp_sec_psy = NULL; secondary_present = false;
    usbpd_check_cp_sec_psy(&pdpm);
    assert(lookups == 2 && !pdpm.cp_sec_psy && errors == 1);
    errors = 0; model_name = "bq2597x-standalone";
    assert(!usbpd_check_ln8000_chg(&pdpm));
    assert(reads == 1 && !errors);
    model_name = "ln8000";
    assert(usbpd_check_ln8000_chg(&pdpm));
    assert(reads == 2 && !errors);
    read_error = -ENODEV;
    assert(!usbpd_check_ln8000_chg(&pdpm));
    assert(reads == 3 && errors == 1 && !ln8000_is_valid);
    return 0;
}
'''
    check('Charge pump detection', support + secondary + model + tests)


if __name__ == '__main__':
    wifi()
    power_supply()
    optional_power_config()
    charge_pump()
