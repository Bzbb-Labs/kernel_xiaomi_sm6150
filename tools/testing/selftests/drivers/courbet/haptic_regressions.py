#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Check optional haptic settings and standby polling from driver source."""
from regressions import ROOT, check, function


def haptics():
    path = 'drivers/input/misc/aw8624_haptic/aw8624.c'
    repeat = function(path, 'static u8 aw8624_repeat_index(')
    standby = function(path, 'static int aw8624_haptic_stop_delay(')
    profile = function(path, 'static int aw8624_parse_dt(')
    mode = profile[profile.index('\taw8624->info.mode ='):
                   profile.index('\n\tval = of_property_read_u32(np, "vib_f0_pre"')]
    header = (ROOT / 'drivers/input/misc/aw8624_haptic/aw8624.h').read_text()
    tables = '\n'.join(line for line in header.splitlines()
                       if line.startswith(('static int wf_repeat[',
                                           'static int wf_s_repeat[')))
    support = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
typedef uint8_t u8;
typedef uint32_t u32;
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define AW8624_REG_GLB_STATE 0x46
#define AW8624_HAPTIC_ACTIVATE_RAM_MODE 0
#define dev_warn(...) warnings++
#define pr_err(...) errors++
#define pr_debug(...) do {} while (0)
struct device { int unused; };
struct device_node { int unused; };
struct aw8624 { struct { u32 mode; } info; };
static int property_result, mode_result, warnings, errors, reads, sleeps;
static unsigned int active_reads;
static u32 count;
static int of_property_read_variable_u32_array(struct device_node *np,
    const char *name, u32 *value, size_t minimum, size_t maximum)
{
    assert(minimum == 1 && maximum == 1);
    if (property_result == 1)
        *value = count;
    return property_result;
}
static int of_property_read_u32(struct device_node *np, const char *name,
                                u32 *value)
{
    assert(!strcmp(name, "vib_mode"));
    if (!mode_result)
        *value = 1;
    return mode_result;
}
static int aw8624_i2c_read(struct aw8624 *aw8624, unsigned char reg,
                          unsigned char *value)
{
    assert(reg == AW8624_REG_GLB_STATE);
    *value = ++reads <= active_reads ? 0x0f : 0x20;
    return 0;
}
static void usleep_range(int minimum, int maximum)
{
    assert(minimum == 2000 && maximum == 2500);
    sleeps++;
}
static int load_mode(struct aw8624 *aw8624)
{
    struct device_node *np = NULL;
    int rc;
''' + mode + r'''
    return 0;
}
'''
    tests = r'''
int main(void)
{
    const int *tables[] = {wf_repeat, wf_s_repeat};
    const size_t sizes[] = {ARRAY_SIZE(wf_repeat), ARRAY_SIZE(wf_s_repeat)};
    for (size_t table = 0; table < ARRAY_SIZE(tables); table++) {
        property_result = -EINVAL;
        warnings = 0;
        assert(aw8624_repeat_index(NULL, NULL, "repeat", tables[table], sizes[table]) == 0);
        assert(!warnings);
        property_result = 1;
        for (count = 1; count <= (u32)tables[table][sizes[table] - 1]; count++) {
            u8 index = aw8624_repeat_index(NULL, NULL, "repeat", tables[table], sizes[table]);
            assert(index < sizes[table] && tables[table][index] >= count);
            assert(!index || tables[table][index - 1] < count);
        }
        assert(!warnings);
        const u32 invalid[] = {0, (u32)tables[table][sizes[table] - 1] + 1, UINT32_MAX};
        for (size_t i = 0; i < ARRAY_SIZE(invalid); i++) {
            count = invalid[i];
            assert(aw8624_repeat_index(NULL, NULL, "repeat", tables[table], sizes[table]) == 0);
        }
        assert(warnings == 3);
        property_result = -EOVERFLOW;
        assert(aw8624_repeat_index(NULL, NULL, "repeat", tables[table], sizes[table]) == 0);
        property_result = -ENODATA;
        assert(aw8624_repeat_index(NULL, NULL, "repeat", tables[table], sizes[table]) == 0);
        assert(warnings == 5);
    }
    struct aw8624 aw8624;
    mode_result = -EINVAL;
    assert(load_mode(&aw8624) == 0 && aw8624.info.mode == 0);
    mode_result = 0;
    assert(load_mode(&aw8624) == 0 && aw8624.info.mode == 1);
    mode_result = -ENODATA;
    assert(load_mode(&aw8624) == -ENODATA);
    assert(aw8624_haptic_stop_delay(&aw8624) == 0);
    assert(reads == 1 && !sleeps && !errors);
    reads = sleeps = 0; active_reads = 2;
    assert(aw8624_haptic_stop_delay(&aw8624) == 0);
    assert(reads == 3 && sleeps == 2 && !errors);
    reads = sleeps = 0; active_reads = 100;
    assert(aw8624_haptic_stop_delay(&aw8624) == 0);
    assert(reads == 100 && sleeps == 100 && errors == 1);
    return 0;
}
'''
    check('Haptic repeat bounds, optional mode and standby polling',
          support + tables + repeat + standby + tests)


if __name__ == '__main__':
    haptics()
