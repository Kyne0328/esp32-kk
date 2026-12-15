#include "hid_report_parser.h"

#include <string.h>

#define HID_TYPE_MAIN   0
#define HID_TYPE_GLOBAL 1
#define HID_TYPE_LOCAL  2

#define HID_MAIN_INPUT      8
#define HID_MAIN_COLLECTION 10
#define HID_MAIN_ENDCOLL    12

#define HID_GLOBAL_USAGE_PAGE 0
#define HID_GLOBAL_LOG_MIN    1
#define HID_GLOBAL_LOG_MAX    2
#define HID_GLOBAL_REPORT_SIZE 7
#define HID_GLOBAL_REPORT_ID   8
#define HID_GLOBAL_REPORT_COUNT 9
#define HID_GLOBAL_PUSH         10
#define HID_GLOBAL_POP          11

#define HID_LOCAL_USAGE     0
#define HID_LOCAL_USAGE_MIN 1
#define HID_LOCAL_USAGE_MAX 2

#define HID_USAGE_PAGE_GENERIC_DESKTOP 0x01
#define HID_USAGE_PAGE_KEYBOARD        0x07
#define HID_USAGE_PAGE_BUTTON          0x09

#define HID_USAGE_X     0x30
#define HID_USAGE_Y     0x31
#define HID_USAGE_WHEEL 0x38

typedef struct {
    uint16_t usage_page;
    int32_t logical_min;
    int32_t logical_max;
    uint8_t report_size;
    uint8_t report_count;
    uint8_t report_id;
} globals_t;

typedef struct {
    uint32_t usages[32];
    uint8_t usage_count;
    uint32_t usage_min;
    uint32_t usage_max;
    bool have_range;
} locals_t;

static uint32_t read_u(const uint8_t *p, uint8_t size)
{
    uint32_t v = 0;
    for (uint8_t i = 0; i < size; i++) {
        v |= (uint32_t)p[i] << (8u * i);
    }
    return v;
}

static int32_t sign_value(uint32_t v, uint8_t size)
{
    const uint8_t bits = (uint8_t)(size * 8u);
    if (bits == 0 || bits >= 32) {
        return (int32_t)v;
    }
    const uint32_t sign = 1u << (bits - 1u);
    if (v & sign) {
        v |= ~((1u << bits) - 1u);
    }
    return (int32_t)v;
}

static void clear_locals(locals_t *l)
{
    memset(l, 0, sizeof(*l));
}

static uint32_t usage_for_index(const locals_t *l, uint8_t index)
{
    if (index < l->usage_count) {
        return l->usages[index];
    }
    if (l->have_range) {
        uint32_t u = l->usage_min + index;
        return u <= l->usage_max ? u : 0;
    }
    return 0;
}

static hid_parsed_keyboard_t *keyboard_for(hid_report_layout_t *out, uint8_t report_id)
{
    for (uint8_t i = 0; i < out->keyboard_count; i++) {
        if (out->keyboards[i].report_id == report_id) {
            return &out->keyboards[i];
        }
    }
    if (out->keyboard_count >= HID_PARSED_MAX_REPORTS) {
        return NULL;
    }
    hid_parsed_keyboard_t *k = &out->keyboards[out->keyboard_count++];
    memset(k, 0, sizeof(*k));
    k->report_id = report_id;
    k->valid = true;
    return k;
}

static hid_parsed_mouse_t *mouse_for(hid_report_layout_t *out, uint8_t report_id)
{
    for (uint8_t i = 0; i < out->mouse_count; i++) {
        if (out->mice[i].report_id == report_id) {
            return &out->mice[i];
        }
    }
    if (out->mouse_count >= HID_PARSED_MAX_REPORTS) {
        return NULL;
    }
    hid_parsed_mouse_t *m = &out->mice[out->mouse_count++];
    memset(m, 0, sizeof(*m));
    m->report_id = report_id;
    m->valid = true;
    return m;
}

static void set_field(hid_parsed_field_t *f, uint16_t bit_offset, uint8_t bit_size,
                      int32_t logical_min)
{
    f->valid = true;
    f->bit_offset = bit_offset;
    f->bit_size = bit_size;
    f->logical_min = logical_min;
}

bool hid_report_layout_parse(const uint8_t *desc, size_t len, hid_report_layout_t *out)
{
    if (!desc || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    globals_t g = {0};
    globals_t global_stack[4];
    uint8_t global_depth = 0;
    locals_t l = {0};
    uint16_t bit_offsets[256] = {0};

    for (size_t pos = 0; pos < len;) {
        const uint8_t prefix = desc[pos++];
        if (prefix == 0xFE) {
            if (pos + 2 > len) break;
            const uint8_t long_size = desc[pos];
            pos += 2;
            if (pos + long_size > len) break;
            pos += long_size;
            continue;
        }

        uint8_t size = prefix & 0x03u;
        if (size == 3) size = 4;
        const uint8_t type = (prefix >> 2) & 0x03u;
        const uint8_t tag = (prefix >> 4) & 0x0Fu;
        if (pos + size > len) {
            break;
        }
        const uint8_t *data = &desc[pos];
        const uint32_t u = read_u(data, size);
        pos += size;

        if (type == HID_TYPE_GLOBAL) {
            switch (tag) {
            case HID_GLOBAL_USAGE_PAGE: g.usage_page = (uint16_t)u; break;
            case HID_GLOBAL_LOG_MIN: g.logical_min = sign_value(u, size); break;
            case HID_GLOBAL_LOG_MAX: g.logical_max = sign_value(u, size); break;
            case HID_GLOBAL_REPORT_SIZE: g.report_size = (uint8_t)u; break;
            case HID_GLOBAL_REPORT_ID: g.report_id = (uint8_t)u; break;
            case HID_GLOBAL_REPORT_COUNT: g.report_count = (uint8_t)u; break;
            case HID_GLOBAL_PUSH:
                if (global_depth < (uint8_t)(sizeof(global_stack) / sizeof(global_stack[0]))) {
                    global_stack[global_depth++] = g;
                }
                break;
            case HID_GLOBAL_POP:
                if (global_depth > 0) {
                    g = global_stack[--global_depth];
                }
                break;
            default: break;
            }
            continue;
        }

        if (type == HID_TYPE_LOCAL) {
            switch (tag) {
            case HID_LOCAL_USAGE:
                if (l.usage_count < (uint8_t)(sizeof(l.usages) / sizeof(l.usages[0]))) {
                    l.usages[l.usage_count++] = u;
                }
                break;
            case HID_LOCAL_USAGE_MIN:
                l.usage_min = u;
                l.have_range = true;
                break;
            case HID_LOCAL_USAGE_MAX:
                l.usage_max = u;
                l.have_range = true;
                break;
            default:
                break;
            }
            continue;
        }

        if (type != HID_TYPE_MAIN) {
            continue;
        }

        if (tag == HID_MAIN_INPUT) {
            const bool constant = (u & 0x01u) != 0;
            const bool variable = (u & 0x02u) != 0;
            const uint16_t base = bit_offsets[g.report_id];

            if (!constant && g.report_size && g.report_count) {
                if (variable) {
                    for (uint8_t i = 0; i < g.report_count; i++) {
                        const uint32_t usage = usage_for_index(&l, i);
                        const uint16_t off = (uint16_t)(base + (uint16_t)i * g.report_size);

                        if (g.usage_page == HID_USAGE_PAGE_KEYBOARD &&
                            usage >= 0xE0 && usage <= 0xE7) {
                            hid_parsed_keyboard_t *k = keyboard_for(out, g.report_id);
                            if (k) set_field(&k->modifiers[usage - 0xE0], off, g.report_size,
                                             g.logical_min);
                        } else if (g.usage_page == HID_USAGE_PAGE_BUTTON &&
                                   usage >= 1 && usage <= HID_PARSED_MAX_BUTTONS) {
                            hid_parsed_mouse_t *m = mouse_for(out, g.report_id);
                            if (m) set_field(&m->buttons[usage - 1], off, g.report_size,
                                             g.logical_min);
                        } else if (g.usage_page == HID_USAGE_PAGE_GENERIC_DESKTOP) {
                            hid_parsed_mouse_t *m = NULL;
                            if (usage == HID_USAGE_X || usage == HID_USAGE_Y ||
                                usage == HID_USAGE_WHEEL) {
                                m = mouse_for(out, g.report_id);
                            }
                            if (m && usage == HID_USAGE_X) {
                                set_field(&m->x, off, g.report_size, g.logical_min);
                            } else if (m && usage == HID_USAGE_Y) {
                                set_field(&m->y, off, g.report_size, g.logical_min);
                            } else if (m && usage == HID_USAGE_WHEEL) {
                                set_field(&m->wheel, off, g.report_size, g.logical_min);
                            }
                        }
                    }
                } else if (g.usage_page == HID_USAGE_PAGE_KEYBOARD) {
                    hid_parsed_keyboard_t *k = keyboard_for(out, g.report_id);
                    if (k) {
                        k->key_array_valid = true;
                        k->key_array_offset = base;
                        k->key_size = g.report_size;
                        k->key_count = g.report_count > HID_PARSED_MAX_KEYS
                                           ? HID_PARSED_MAX_KEYS
                                           : g.report_count;
                    }
                }
            }
            bit_offsets[g.report_id] =
                (uint16_t)(base + (uint16_t)g.report_size * g.report_count);
            clear_locals(&l);
        } else if (tag == HID_MAIN_COLLECTION || tag == HID_MAIN_ENDCOLL) {
            clear_locals(&l);
        }
    }

    return out->keyboard_count > 0 || out->mouse_count > 0;
}

static uint32_t read_bits(const uint8_t *data, size_t len, uint16_t bit_offset, uint8_t bit_size)
{
    if (!data || bit_size == 0 || bit_size > 32) {
        return 0;
    }
    uint32_t v = 0;
    for (uint8_t i = 0; i < bit_size; i++) {
        const uint32_t bit = (uint32_t)bit_offset + i;
        if ((bit / 8u) >= len) {
            break;
        }
        if (data[bit / 8u] & (1u << (bit % 8u))) {
            v |= 1u << i;
        }
    }
    return v;
}

static int32_t read_field(const uint8_t *data, size_t len, const hid_parsed_field_t *f,
                          uint16_t base_bits)
{
    if (!f->valid) return 0;
    uint32_t v = read_bits(data, len, (uint16_t)(base_bits + f->bit_offset), f->bit_size);
    if (f->logical_min < 0 && f->bit_size < 32 && f->bit_size > 0) {
        const uint32_t sign = 1u << (f->bit_size - 1u);
        if (v & sign) {
            v |= ~((1u << f->bit_size) - 1u);
        }
    }
    return (int32_t)v;
}

static bool report_matches(uint8_t report_id, const uint8_t *report, size_t len,
                           uint16_t *base_bits)
{
    if (report_id == 0) {
        *base_bits = 0;
        return true;
    }
    if (len < 1 || report[0] != report_id) {
        return false;
    }
    *base_bits = 8;
    return true;
}

bool hid_report_decode_keyboard(const hid_report_layout_t *layout, const uint8_t *report,
                                size_t len, uint8_t *modifiers,
                                uint8_t keys[HID_PARSED_MAX_KEYS])
{
    if (!layout || !report || !modifiers || !keys) return false;

    for (uint8_t i = 0; i < layout->keyboard_count; i++) {
        const hid_parsed_keyboard_t *k = &layout->keyboards[i];
        uint16_t base = 0;
        if (!report_matches(k->report_id, report, len, &base)) continue;

        uint8_t mods = 0;
        for (uint8_t m = 0; m < 8; m++) {
            if (k->modifiers[m].valid && read_field(report, len, &k->modifiers[m], base)) {
                mods |= (uint8_t)(1u << m);
            }
        }

        uint8_t out_keys[HID_PARSED_MAX_KEYS] = {0};
        if (k->key_array_valid && k->key_size > 0 && k->key_size <= 16) {
            for (uint8_t n = 0; n < k->key_count; n++) {
                uint32_t key = read_bits(report, len,
                    (uint16_t)(base + k->key_array_offset + (uint16_t)n * k->key_size),
                    k->key_size);
                if (key >= 0x01 && key <= 0x03) key = 0;
                out_keys[n] = (uint8_t)key;
            }
        }

        *modifiers = mods;
        memcpy(keys, out_keys, sizeof(out_keys));
        return true;
    }
    return false;
}

bool hid_report_decode_mouse(const hid_report_layout_t *layout, const uint8_t *report,
                             size_t len, uint8_t *buttons, int32_t *dx, int32_t *dy,
                             int32_t *wheel)
{
    if (!layout || !report || !buttons || !dx || !dy || !wheel) return false;

    for (uint8_t i = 0; i < layout->mouse_count; i++) {
        const hid_parsed_mouse_t *m = &layout->mice[i];
        uint16_t base = 0;
        if (!report_matches(m->report_id, report, len, &base)) continue;

        uint8_t b = 0;
        bool has_button_field = false;
        for (uint8_t n = 0; n < HID_PARSED_MAX_BUTTONS; n++) {
            if (m->buttons[n].valid) {
                has_button_field = true;
                if (read_field(report, len, &m->buttons[n], base)) {
                    b |= (uint8_t)(1u << n);
                }
            }
        }

        *buttons = b;
        *dx = read_field(report, len, &m->x, base);
        *dy = read_field(report, len, &m->y, base);
        *wheel = read_field(report, len, &m->wheel, base);
        return m->x.valid || m->y.valid || m->wheel.valid || has_button_field;
    }
    return false;
}
