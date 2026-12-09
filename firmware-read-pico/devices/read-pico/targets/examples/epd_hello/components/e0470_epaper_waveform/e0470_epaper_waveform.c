/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * E0470A01 waveform assembly: 14-zone EPDW package, threshold DU,
 * GL16 white-to-white compensation tick, and 8-phase follow DU.
 * Changing panel waveforms voids the warranty.
 */

#include "e0470_epaper_waveform.h"

#include <string.h>

#include "e0470_epdw_pkg.h"
#include "du.h"
#include "gc16.h"
#include "gl16.h"
#include "gray8_gc16.h"
#include "gray8_gl16.h"

#define EPDW_HEADER_SIZE   40U
#define EPDW_PHASE_BYTES   64U
#define EPDW_MODE_REC_SIZE 16U
#define EPDW_IDX_REC_SIZE  8U

#define EPDW_MODE_DU   1U
#define EPDW_MODE_GC16 2U
#define EPDW_MODE_GL16 5U

static const EpdWaveformTempInterval e0470_static_intervals[] = {
    { .min = 0, .max = 50 },
};

static inline uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline int16_t read_le16s(const uint8_t *p)
{
    return (int16_t)read_le16(p);
}

static inline uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t crc32_ieee(const uint8_t *buf, size_t len)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

static inline void lut_or(uint8_t (*data)[16][4], int f, int to, int from, int action)
{
    data[f][to][from / 4] |= (uint8_t)(action << (6 - 2 * (from % 4)));
}

static inline int lut_get(const uint8_t (*data)[16][4], int f, int to, int from)
{
    return (data[f][to][from / 4] >> (6 - 2 * (from % 4))) & 3;
}

void e0470_follow_lut_build(int frames, uint8_t (*dst)[16][4])
{
    memset(dst, 0, (size_t)frames * 16U * 4U);
    const int black_max = frames < E0470_FOLLOW_BLACK_FRAMES ? frames : E0470_FOLLOW_BLACK_FRAMES;
    const int white_max = frames < E0470_FOLLOW_WHITE_FRAMES ? frames : E0470_FOLLOW_WHITE_FRAMES;
    for (int to = 0; to < 16; to++) {
        for (int from = 0; from < 16; from++) {
            if (to == from) continue;
            const int diff = to > from ? to - from : from - to;
            const int action = to > from ? 2 : 1;
            const int budget = action == 2 ? white_max : black_max;
            const int pushes = (diff * budget + 14) / 15;
            for (int f = 0; f < pushes; f++) lut_or(dst, f, to, from, action);
        }
    }
}

/* ---- Follow DU (8 phases, built at boot) ---- */
static uint8_t e0470_follow_data[E0470_FOLLOW_FRAMES][16][4];
static const EpdWaveformPhases e0470_follow_phases = {
    .phases = E0470_FOLLOW_FRAMES,
    .luts = (const uint8_t *)&e0470_follow_data[0],
    .phase_times = NULL,
};
static const EpdWaveformPhases *e0470_follow_ranges[] = { &e0470_follow_phases };
static const EpdWaveformMode e0470_follow_mode = {
    .type = 1,
    .temp_ranges = 1,
    .range_data = &e0470_follow_ranges[0],
};
static const EpdWaveformMode *e0470_follow_modes[] = { &e0470_follow_mode };

const EpdWaveform E0470_FOLLOW_WAVEFORM = {
    .num_modes = 1,
    .num_temp_ranges = 1,
    .mode_data = e0470_follow_modes,
    .temp_intervals = e0470_static_intervals,
};

/* ---- Threshold DU + GL16 white-tick builders ---- */
static void e0470_threshold_du_build(const uint8_t (*src)[16][4], int phases, uint8_t (*dst)[16][4])
{
    memset(dst, 0, (size_t)phases * 16U * 4U);
    for (int to = 0; to < 16; to++) {
        const int to_bin = to < 8 ? 0 : 15;
        for (int from = 0; from < 16; from++) {
            for (int f = 0; f < phases; f++) {
                const int action = lut_get(src, f, to_bin, from);
                if (action != 0) lut_or(dst, f, to, from, action);
            }
        }
    }
}

static int e0470_gl16_white_tick(uint8_t (*data)[16][4], int phases)
{
    int tick = -1;
    for (int f = phases - 1; f >= 0; f--) {
        for (int from = 0; from < 15; from++) {
            if (lut_get(data, f, 15, from) == 2) {
                tick = f;
                break;
            }
        }
        if (tick >= 0) break;
    }
    if (tick < 0) tick = phases > 2 ? phases - 3 : 0;
    lut_or(data, tick, 15, 15, 2);
    return tick;
}

/* ---- Active multi-zone runtime waveform (E0470_WAVEFORM) ---- */
static uint8_t s_active_du_data[E0470_EPDW_MAX_DU_PHASES][16][4];
static uint8_t s_active_gl16_data[E0470_EPDW_MAX_GRAY_PHASES][16][4];

static EpdWaveformPhases s_active_du_phases = {
    .phases = E0470_FULL_DU_FRAMES,
    .luts = (const uint8_t *)&s_active_du_data[0],
    .phase_times = NULL,
};
static EpdWaveformPhases s_active_gc16_phases = {
    .phases = E0470_FULL_GC16_FRAMES,
    .luts = (const uint8_t *)&e0470_full_gc16_data[0],
    .phase_times = NULL,
};
static EpdWaveformPhases s_active_gl16_phases = {
    .phases = E0470_FULL_GL16_FRAMES,
    .luts = (const uint8_t *)&s_active_gl16_data[0],
    .phase_times = NULL,
};

static const EpdWaveformPhases *s_active_du_ranges[] = { &s_active_du_phases };
static const EpdWaveformPhases *s_active_gc16_ranges[] = { &s_active_gc16_phases };
static const EpdWaveformPhases *s_active_gl16_ranges[] = { &s_active_gl16_phases };

static const EpdWaveformMode s_active_du_mode = {
    .type = 1,
    .temp_ranges = 1,
    .range_data = &s_active_du_ranges[0],
};
static const EpdWaveformMode s_active_gc16_mode = {
    .type = 2,
    .temp_ranges = 1,
    .range_data = &s_active_gc16_ranges[0],
};
static const EpdWaveformMode s_active_gl16_mode = {
    .type = 5,
    .temp_ranges = 1,
    .range_data = &s_active_gl16_ranges[0],
};
static const EpdWaveformMode *s_active_modes[] = {
    &s_active_du_mode,
    &s_active_gc16_mode,
    &s_active_gl16_mode,
};
static EpdWaveformTempInterval s_active_interval = { .min = 0, .max = 50 };

const EpdWaveform E0470_WAVEFORM = {
    .num_modes = 3,
    .num_temp_ranges = 1,
    .mode_data = s_active_modes,
    .temp_intervals = &s_active_interval,
};

/* ---- Static fallback & 8-gray waveforms ---- */
static const EpdWaveformMode *e0470_full_modes[] = {
    &e0470_full_du_mode,
    &e0470_full_gc16_mode,
    &e0470_full_gl16_mode,
};

const EpdWaveform E0470_FULL_WAVEFORM = {
    .num_modes = 3,
    .num_temp_ranges = 1,
    .mode_data = e0470_full_modes,
    .temp_intervals = e0470_static_intervals,
};

static const EpdWaveformMode *e0470_gray8_modes[] = {
    &s_active_du_mode,
    &e0470_gray8_gc16_mode,
    &e0470_gray8_gl16_mode,
};

const EpdWaveform E0470_GRAY8_WAVEFORM = {
    .num_modes = 3,
    .num_temp_ranges = 1,
    .mode_data = e0470_gray8_modes,
    .temp_intervals = e0470_static_intervals,
};

/* ---- EPDW parsed state ---- */
typedef struct {
    uint32_t offset;
    uint16_t phases;
} epdw_entry_t;

static bool s_initialized;
static bool s_epdw_valid;
static int s_temp_count;
static int16_t s_temp_bounds[E0470_EPDW_MAX_TEMPS * 2];
static epdw_entry_t s_epdw_du[E0470_EPDW_MAX_TEMPS];
static epdw_entry_t s_epdw_gc16[E0470_EPDW_MAX_TEMPS];
static epdw_entry_t s_epdw_gl16[E0470_EPDW_MAX_TEMPS];
static int s_current_zone = -1;
static e0470_temp_zone_info_t s_zone_info;

static bool parse_epdw_package(void)
{
    const uint8_t *pkg = e0470_epdw_pkg_data;
    const size_t pkg_len = e0470_epdw_pkg_size;
    if (!pkg || pkg_len < EPDW_HEADER_SIZE) return false;
    if (memcmp(pkg, "EPDW", 4) != 0) return false;

    const uint16_t version = read_le16(pkg + 4);
    const uint16_t hdr_size = read_le16(pkg + 6);
    const uint8_t mode_count = pkg[8];
    const uint8_t temp_count = pkg[9];
    const uint16_t phase_bytes = read_le16(pkg + 10);
    const uint32_t temp_off = read_le32(pkg + 12);
    const uint32_t mode_off = read_le32(pkg + 16);
    const uint32_t idx_off = read_le32(pkg + 20);
    const uint32_t data_off = read_le32(pkg + 24);
    const uint32_t total_size = read_le32(pkg + 28);
    const uint32_t expected_crc = read_le32(pkg + 32);

    if (version != 1U || hdr_size != EPDW_HEADER_SIZE || mode_count != 3U) return false;
    if (temp_count < 1U || temp_count > E0470_EPDW_MAX_TEMPS) return false;
    if (phase_bytes != EPDW_PHASE_BYTES || total_size != (uint32_t)pkg_len) return false;
    if (crc32_ieee(pkg + EPDW_HEADER_SIZE, total_size - EPDW_HEADER_SIZE) != expected_crc) {
        return false;
    }

    const size_t temp_bytes = (size_t)temp_count * 4U;
    const size_t mode_bytes = (size_t)mode_count * EPDW_MODE_REC_SIZE;
    const size_t idx_bytes = (size_t)mode_count * (size_t)temp_count * EPDW_IDX_REC_SIZE;
    if (temp_off < EPDW_HEADER_SIZE || temp_off + temp_bytes > total_size) return false;
    if (mode_off < EPDW_HEADER_SIZE || mode_off + mode_bytes > total_size) return false;
    if (idx_off < EPDW_HEADER_SIZE || idx_off + idx_bytes > total_size) return false;
    if (data_off < EPDW_HEADER_SIZE || data_off > total_size) return false;

    int slot_du = -1;
    int slot_gc16 = -1;
    int slot_gl16 = -1;
    for (int m = 0; m < (int)mode_count; m++) {
        const uint8_t mtype = pkg[mode_off + (size_t)m * EPDW_MODE_REC_SIZE];
        if (mtype == EPDW_MODE_DU) slot_du = m;
        else if (mtype == EPDW_MODE_GC16) slot_gc16 = m;
        else if (mtype == EPDW_MODE_GL16) slot_gl16 = m;
    }
    if (slot_du < 0 || slot_gc16 < 0 || slot_gl16 < 0) return false;

    for (int t = 0; t < (int)temp_count; t++) {
        const size_t boff = (size_t)temp_off + (size_t)t * 4U;
        s_temp_bounds[t * 2] = read_le16s(pkg + boff);
        s_temp_bounds[t * 2 + 1] = read_le16s(pkg + boff + 2U);

        const int slots[3] = { slot_du, slot_gc16, slot_gl16 };
        const uint16_t max_ph[3] = {
            E0470_EPDW_MAX_DU_PHASES, E0470_EPDW_MAX_GRAY_PHASES, E0470_EPDW_MAX_GRAY_PHASES
        };
        epdw_entry_t *dsts[3] = { &s_epdw_du[t], &s_epdw_gc16[t], &s_epdw_gl16[t] };

        for (int k = 0; k < 3; k++) {
            const size_t eoff = (size_t)idx_off + ((size_t)slots[k] * (size_t)temp_count + (size_t)t) * EPDW_IDX_REC_SIZE;
            const uint32_t tbl_off = read_le32(pkg + eoff);
            const uint16_t phases = read_le16(pkg + eoff + 4U);
            if (phases == 0U || phases > max_ph[k] || tbl_off < data_off) return false;
            const size_t bytes = (size_t)phases * EPDW_PHASE_BYTES;
            if ((size_t)tbl_off > (size_t)total_size || bytes > (size_t)total_size - (size_t)tbl_off) {
                return false;
            }
            dsts[k]->offset = tbl_off;
            dsts[k]->phases = phases;
        }
    }

    s_temp_count = (int)temp_count;
    return true;
}

static void load_fallback_tables(void)
{
    e0470_threshold_du_build(e0470_full_du_data, E0470_FULL_DU_FRAMES, s_active_du_data);
    s_active_du_phases.phases = E0470_FULL_DU_FRAMES;
    s_active_du_phases.luts = (const uint8_t *)&s_active_du_data[0];

    s_active_gc16_phases.phases = E0470_FULL_GC16_FRAMES;
    s_active_gc16_phases.luts = (const uint8_t *)&e0470_full_gc16_data[0];

    memcpy(s_active_gl16_data, e0470_full_gl16_data, sizeof(e0470_full_gl16_data));
    const int tick = e0470_gl16_white_tick(s_active_gl16_data, E0470_FULL_GL16_FRAMES);
    s_active_gl16_phases.phases = E0470_FULL_GL16_FRAMES;
    s_active_gl16_phases.luts = (const uint8_t *)&s_active_gl16_data[0];

    s_active_interval.min = 0;
    s_active_interval.max = 50;
    s_current_zone = 0;
    s_zone_info = (e0470_temp_zone_info_t){
        .zone_index = 0,
        .temp_min_c = 0,
        .temp_max_c = 50,
        .du_phases = E0470_FULL_DU_FRAMES,
        .gc16_phases = E0470_FULL_GC16_FRAMES,
        .gl16_phases = E0470_FULL_GL16_FRAMES,
        .gl16_white_tick_phase = tick,
        .using_epdw = false,
    };
}

static void load_epdw_zone(int zone_idx)
{
    const epdw_entry_t *du = &s_epdw_du[zone_idx];
    const epdw_entry_t *gc = &s_epdw_gc16[zone_idx];
    const epdw_entry_t *gl = &s_epdw_gl16[zone_idx];

    const uint8_t (*du_src)[16][4] = (const uint8_t (*)[16][4])(e0470_epdw_pkg_data + du->offset);
    e0470_threshold_du_build(du_src, (int)du->phases, s_active_du_data);
    s_active_du_phases.phases = (int)du->phases;
    s_active_du_phases.luts = (const uint8_t *)&s_active_du_data[0];

    s_active_gc16_phases.phases = (int)gc->phases;
    s_active_gc16_phases.luts = e0470_epdw_pkg_data + gc->offset;

    memcpy(s_active_gl16_data, e0470_epdw_pkg_data + gl->offset, (size_t)gl->phases * EPDW_PHASE_BYTES);
    const int tick = e0470_gl16_white_tick(s_active_gl16_data, (int)gl->phases);
    s_active_gl16_phases.phases = (int)gl->phases;
    s_active_gl16_phases.luts = (const uint8_t *)&s_active_gl16_data[0];

    s_active_interval.min = s_temp_bounds[zone_idx * 2];
    s_active_interval.max = s_temp_bounds[zone_idx * 2 + 1];
    s_current_zone = zone_idx;
    s_zone_info = (e0470_temp_zone_info_t){
        .zone_index = zone_idx,
        .temp_min_c = s_active_interval.min,
        .temp_max_c = s_active_interval.max,
        .du_phases = (int)du->phases,
        .gc16_phases = (int)gc->phases,
        .gl16_phases = (int)gl->phases,
        .gl16_white_tick_phase = tick,
        .using_epdw = true,
    };
}

int e0470_temp_range_index(int temp_c, const int16_t *bounds, int count)
{
    if (!bounds || count < 1) return -1;
    int i = 0;
    while (i < count - 1 && temp_c >= (int)bounds[2 * i + 1]) i++;
    return i;
}

int e0470_temp_range_hysteresis(int temp_c, int prev_idx, const int16_t *bounds, int count)
{
    int next = e0470_temp_range_index(temp_c, bounds, count);
    if (next < 0 || next == prev_idx) return -1;
    if (prev_idx >= 0 && prev_idx < count) {
        const bool below = (prev_idx != 0) && (temp_c < (int)bounds[prev_idx * 2] - 1);
        const bool above = (prev_idx != count - 1) && (temp_c > (int)bounds[prev_idx * 2 + 1]);
        if (!below && !above) return -1;
    }
    return next;
}

int e0470_compensate_panel_temp(int raw_sensor_temp_c)
{
    if (raw_sensor_temp_c < -20 || raw_sensor_temp_c > 80) {
        return E0470_DEFAULT_TEMP_C;
    }
    int panel_c = raw_sensor_temp_c - E0470_PANEL_TEMP_OFFSET_C;
    if (panel_c > E0470_PANEL_TEMP_MAX_C) {
        panel_c = E0470_PANEL_TEMP_MAX_C;
    }
    return panel_c;
}

bool e0470_waveform_epdw_valid(void)
{
    return s_epdw_valid;
}

bool e0470_waveform_select_temp(int panel_temp_c, e0470_temp_zone_info_t *out_info)
{
    if (!s_initialized) {
        e0470_waveform_init();
    }
    if (!s_epdw_valid) {
        if (out_info) *out_info = s_zone_info;
        return false;
    }

    int target = -1;
    if (s_current_zone < 0) {
        target = e0470_temp_range_index(panel_temp_c, s_temp_bounds, s_temp_count);
    } else {
        target = e0470_temp_range_hysteresis(panel_temp_c, s_current_zone, s_temp_bounds, s_temp_count);
    }

    const bool changed = (target >= 0 && target != s_current_zone);
    if (changed) {
        load_epdw_zone(target);
    }
    if (out_info) *out_info = s_zone_info;
    return changed;
}

void e0470_waveform_get_zone_info(e0470_temp_zone_info_t *out_info)
{
    if (out_info) *out_info = s_zone_info;
}

const EpdWaveformPhases *e0470_waveform_phases(const EpdWaveform *waveform, int mode)
{
    if (waveform == NULL) return NULL;
    const int type = mode & 0x3F;
    for (int i = 0; i < waveform->num_modes; i++) {
        if (waveform->mode_data[i]->type == type) return waveform->mode_data[i]->range_data[0];
    }
    return NULL;
}

int e0470_phase_action(const EpdWaveformPhases *phases, int phase, int to, int from)
{
    if (phases == NULL || phases->luts == NULL) return 0;
    if (phase < 0 || phase >= phases->phases) return 0;
    if ((unsigned)to > 15U || (unsigned)from > 15U) return 0;
    const uint8_t *cell = phases->luts + ((size_t)phase * 16U + (size_t)to) * 4U + (size_t)(from / 4);
    return (*cell >> (6 - 2 * (from % 4))) & 3;
}

void e0470_waveform_init(void)
{
    e0470_follow_lut_build(E0470_FOLLOW_FRAMES, e0470_follow_data);
    s_epdw_valid = parse_epdw_package();
    s_current_zone = -1;
    s_initialized = true;

    if (s_epdw_valid) {
        (void)e0470_waveform_select_temp(E0470_DEFAULT_TEMP_C, NULL);
    } else {
        load_fallback_tables();
    }
}
