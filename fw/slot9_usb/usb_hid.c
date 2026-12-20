/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-testable USB HID Report Descriptor Parser, Keymap, and Report Decoder */

#include "usb_hid.h"

#define HID_ITEM_TYPE_MAIN   0u
#define HID_ITEM_TYPE_GLOBAL 1u
#define HID_ITEM_TYPE_LOCAL  2u

#define HID_MAIN_INPUT       0x8u
#define HID_MAIN_OUTPUT      0x9u

#define HID_GLOBAL_USAGE_PAGE 0x0u
#define HID_GLOBAL_LOG_MIN    0x1u
#define HID_GLOBAL_LOG_MAX    0x2u
#define HID_GLOBAL_REP_SIZE   0x7u
#define HID_GLOBAL_REP_ID     0x8u
#define HID_GLOBAL_REP_COUNT  0x9u
#define HID_GLOBAL_PUSH       0xAu
#define HID_GLOBAL_POP        0xBu

#define HID_LOCAL_USAGE       0x0u
#define HID_LOCAL_USAGE_MIN   0x1u
#define HID_LOCAL_USAGE_MAX   0x2u

#define HID_PAGE_GENERIC_DESKTOP 0x01u
#define HID_PAGE_KEYBOARD        0x07u
#define HID_PAGE_LEDS            0x08u
#define HID_PAGE_BUTTON          0x09u
#define HID_PAGE_DIGITIZER       0x0Du

#define HID_MAX_LOCAL_USAGES 24u
#define HID_GLOBAL_STACK_MAX 4u

typedef struct {
    uint32_t usage_page;
    int32_t  logical_min;
    int32_t  logical_max;
    uint32_t report_size;
    uint32_t report_count;
    uint8_t  report_id;
} hid_global_state_t;

typedef struct {
    uint32_t usages[HID_MAX_LOCAL_USAGES];
    uint16_t usage_count;
    uint32_t usage_min;
    uint32_t usage_max;
    uint8_t  has_range;
} hid_local_state_t;

static void hid_memzero(void *p, uint32_t n)
{
    uint8_t *b = (uint8_t *)p;
    for (uint32_t i = 0u; i < n; i++)
        b[i] = 0u;
}

static uint32_t read_le_uint(const uint8_t *p, uint8_t sz)
{
    uint32_t v = 0u;
    for (uint8_t i = 0u; i < sz; i++)
        v |= ((uint32_t)p[i]) << (8u * i);
    return v;
}

static int32_t read_le_sint(const uint8_t *p, uint8_t sz)
{
    uint32_t v = read_le_uint(p, sz);
    if (sz == 1u && (v & 0x80u))
        v |= 0xFFFFFF00u;
    else if (sz == 2u && (v & 0x8000u))
        v |= 0xFFFF0000u;
    return (int32_t)v;
}

static uint32_t local_usage_at(const hid_local_state_t *loc, uint32_t idx, uint16_t global_page)
{
    uint32_t u = 0u;
    if (loc->has_range) {
        uint32_t span = (loc->usage_max >= loc->usage_min) ? (loc->usage_max - loc->usage_min) : 0u;
        uint32_t off  = (idx <= span) ? idx : span;
        u = loc->usage_min + off;
    } else if (loc->usage_count > 0u) {
        u = (idx < loc->usage_count) ? loc->usages[idx] : loc->usages[loc->usage_count - 1u];
    } else {
        return 0u;
    }
    if ((u >> 16) == 0u)
        u |= ((uint32_t)global_page << 16);
    return u;
}

static hid_input_report_t *find_or_alloc_report(hid_device_caps_t *caps, uint8_t report_id)
{
    for (uint8_t i = 0u; i < caps->report_count; i++) {
        if (caps->reports[i].report_id == report_id)
            return &caps->reports[i];
    }
    if (caps->report_count >= HID_MAX_REPORTS)
        return 0;
    hid_input_report_t *r = &caps->reports[caps->report_count++];
    hid_memzero(r, (uint32_t)sizeof(*r));
    r->report_id = report_id;
    return r;
}

static void record_field(hid_field_t *f, uint16_t bit_off, uint8_t bit_sz, const hid_global_state_t *g)
{
    f->present     = 1u;
    f->bit_offset  = bit_off;
    f->bit_size    = bit_sz;
    f->logical_min = g->logical_min;
    f->logical_max = (g->logical_max >= g->logical_min) ? g->logical_max : g->logical_min;
    f->is_signed   = (g->logical_min < 0) ? 1u : 0u;
}

static void parse_input_item(hid_device_caps_t *caps,
                             const hid_global_state_t *g,
                             const hid_local_state_t *loc,
                             uint32_t flags)
{
    if (g->report_size == 0u || g->report_count == 0u || g->report_size > 32u || g->report_count > 512u)
        return;

    hid_input_report_t *rep = find_or_alloc_report(caps, g->report_id);
    if (!rep)
        return;

    if (g->report_id != 0u) {
        caps->has_report_ids = 1u;
        if (rep->total_bits < 8u)
            rep->total_bits = 8u;
    }

    uint16_t bit_base   = rep->total_bits;
    uint32_t field_bits = g->report_size * g->report_count;
    if ((uint32_t)rep->total_bits + field_bits > 4096u)
        return;
    rep->total_bits = (uint16_t)(rep->total_bits + field_bits);

    int is_const    = (flags & 0x01u) != 0u;
    int is_variable = (flags & 0x02u) != 0u;
    int is_relative = (flags & 0x04u) != 0u;
    if (is_const)
        return;

    uint16_t gpage = (uint16_t)(g->usage_page & 0xFFFFu);

    if (!is_variable && gpage == HID_PAGE_KEYBOARD && g->report_size == 8u) {
        uint32_t cnt = g->report_count;
        if (cnt > HID_MAX_KEY_ARRAY)
            cnt = HID_MAX_KEY_ARRAY;
        if (rep->key_array_count == 0u) {
            rep->key_array_bit_offset = bit_base;
            rep->key_array_count      = (uint8_t)cnt;
            rep->kinds |= HID_CAP_KEYBOARD;
        }
        return;
    }

    if (is_variable && gpage == HID_PAGE_KEYBOARD && g->report_size == 1u) {
        uint32_t first_u = local_usage_at(loc, 0u, gpage) & 0xFFFFu;
        if (first_u == 0xE0u && g->report_count >= 8u && !rep->has_mod_bits) {
            rep->has_mod_bits   = 1u;
            rep->mod_bit_offset = bit_base;
            rep->kinds |= HID_CAP_KEYBOARD;
            return;
        }
        if (first_u <= 0x04u && g->report_count >= 64u && !rep->nkro_present) {
            uint16_t cnt = (uint16_t)((g->report_count > 256u) ? 256u : g->report_count);
            rep->nkro_present    = 1u;
            rep->nkro_usage_min  = (uint8_t)first_u;
            rep->nkro_bit_offset = bit_base;
            rep->nkro_bit_count  = cnt;
            rep->kinds |= HID_CAP_KEYBOARD;
            return;
        }
    }

    if (!is_variable)
        return;

    for (uint32_t i = 0u; i < g->report_count; i++) {
        uint16_t off  = (uint16_t)(bit_base + i * g->report_size);
        uint8_t  bsz  = (uint8_t)g->report_size;
        uint32_t full = local_usage_at(loc, i, gpage);
        uint16_t page = (uint16_t)(full >> 16);
        uint16_t u    = (uint16_t)(full & 0xFFFFu);

        if (page == HID_PAGE_KEYBOARD) {
            if (u == 0xE0u && bsz == 1u && !rep->has_mod_bits && (i + 8u <= g->report_count)) {
                rep->has_mod_bits   = 1u;
                rep->mod_bit_offset = off;
                rep->kinds |= HID_CAP_KEYBOARD;
            }
        } else if (page == HID_PAGE_BUTTON && bsz == 1u) {
            if (u >= 1u && u <= HID_MAX_BUTTONS) {
                uint8_t btn_idx = (uint8_t)(u - 1u);
                if (rep->button_count <= btn_idx)
                    rep->button_count = (uint8_t)(btn_idx + 1u);
                rep->button_bit_offset[btn_idx] = off;
                if (!(rep->kinds & HID_CAP_TABLET_ABS))
                    rep->kinds |= HID_CAP_MOUSE_REL;
            }
        } else if (page == HID_PAGE_DIGITIZER && u == 0x42u && bsz == 1u) {
            record_field(&rep->tip_switch, off, bsz, g);
            rep->kinds |= HID_CAP_TABLET_ABS;
        } else if (page == HID_PAGE_GENERIC_DESKTOP) {
            if (u == 0x30u) {
                if (is_relative) {
                    record_field(&rep->rel_x, off, bsz, g);
                    rep->kinds |= HID_CAP_MOUSE_REL;
                } else {
                    record_field(&rep->abs_x, off, bsz, g);
                    rep->kinds = (uint8_t)((rep->kinds & ~HID_CAP_MOUSE_REL) | HID_CAP_TABLET_ABS);
                }
            } else if (u == 0x31u) {
                if (is_relative) {
                    record_field(&rep->rel_y, off, bsz, g);
                    rep->kinds |= HID_CAP_MOUSE_REL;
                } else {
                    record_field(&rep->abs_y, off, bsz, g);
                    rep->kinds = (uint8_t)((rep->kinds & ~HID_CAP_MOUSE_REL) | HID_CAP_TABLET_ABS);
                }
            } else if (u == 0x38u) {
                record_field(&rep->wheel_v, off, bsz, g);
                rep->kinds |= HID_CAP_MOUSE_REL;
            }
        }
    }
}

static void parse_output_item(hid_device_caps_t *caps,
                              const hid_global_state_t *g,
                              const hid_local_state_t *loc,
                              uint32_t flags)
{
    if (g->report_size == 0u || g->report_count == 0u || g->report_size > 8u || g->report_count > 64u)
        return;

    uint16_t gpage = (uint16_t)(g->usage_page & 0xFFFFu);
    int is_const    = (flags & 0x01u) != 0u;
    int is_variable = (flags & 0x02u) != 0u;

    uint16_t base = caps->led_out_bits;
    if (g->report_id != 0u) {
        if (!caps->has_led_out || caps->led_report_id != g->report_id) {
            caps->led_out_bits = 8u;
            base = 8u;
        }
    }

    uint32_t fbits = g->report_size * g->report_count;
    if (gpage == HID_PAGE_LEDS && !is_const && is_variable && g->report_size == 1u) {
        caps->has_led_out   = 1u;
        caps->led_report_id = g->report_id;
        for (uint32_t i = 0u; i < g->report_count; i++) {
            uint32_t full = local_usage_at(loc, i, gpage);
            uint16_t u = (uint16_t)(full & 0xFFFFu);
            if ((full >> 16) == HID_PAGE_LEDS && u >= 1u && u <= 5u)
                caps->led_bit_offset[u - 1u] = (uint16_t)(base + i);
        }
        caps->led_out_bits = (uint16_t)(base + fbits);
    } else if (caps->has_led_out && caps->led_report_id == g->report_id) {
        caps->led_out_bits = (uint16_t)(base + fbits);
    }
}

int hid_parse_report_descriptor(const uint8_t *desc, uint16_t len, hid_device_caps_t *out)
{
    if (!desc || len == 0u || !out)
        return -1;

    hid_memzero(out, (uint32_t)sizeof(*out));

    hid_global_state_t g;
    hid_global_state_t gstack[HID_GLOBAL_STACK_MAX];
    hid_local_state_t  loc;
    hid_memzero(&g, (uint32_t)sizeof(g));
    hid_memzero(&loc, (uint32_t)sizeof(loc));
    uint8_t sp = 0u;

    uint16_t pos = 0u;
    while (pos < len) {
        uint8_t prefix = desc[pos++];
        if (prefix == 0xFEu) {
            if (pos + 2u > len)
                return -1;
            uint8_t dsz = desc[pos];
            pos += 2u;
            if ((uint32_t)pos + dsz > len)
                return -1;
            pos = (uint16_t)(pos + dsz);
            continue;
        }

        uint8_t bsize = prefix & 0x03u;
        uint8_t sz    = (bsize == 3u) ? 4u : bsize;
        uint8_t btype = (prefix >> 2) & 0x03u;
        uint8_t btag  = (prefix >> 4) & 0x0Fu;

        if ((uint32_t)pos + sz > len)
            return -1;

        const uint8_t *data = &desc[pos];
        pos = (uint16_t)(pos + sz);

        if (btype == HID_ITEM_TYPE_GLOBAL) {
            switch (btag) {
            case HID_GLOBAL_USAGE_PAGE: g.usage_page   = read_le_uint(data, sz); break;
            case HID_GLOBAL_LOG_MIN:    g.logical_min  = read_le_sint(data, sz); break;
            case HID_GLOBAL_LOG_MAX:
                g.logical_max = read_le_sint(data, sz);
                if (g.logical_min >= 0 && g.logical_max < 0 && (sz == 1u || sz == 2u))
                    g.logical_max = (int32_t)read_le_uint(data, sz);
                break;
            case HID_GLOBAL_REP_SIZE:   g.report_size  = read_le_uint(data, sz); break;
            case HID_GLOBAL_REP_ID:     g.report_id    = (uint8_t)(read_le_uint(data, sz) & 0xFFu); break;
            case HID_GLOBAL_REP_COUNT:  g.report_count = read_le_uint(data, sz); break;
            case HID_GLOBAL_PUSH:
                if (sp >= HID_GLOBAL_STACK_MAX)
                    return -1;
                gstack[sp++] = g;
                break;
            case HID_GLOBAL_POP:
                if (sp == 0u)
                    return -1;
                g = gstack[--sp];
                break;
            default:
                break;
            }
        } else if (btype == HID_ITEM_TYPE_LOCAL) {
            uint32_t val = read_le_uint(data, sz);
            if (btag == HID_LOCAL_USAGE) {
                if (loc.usage_count < HID_MAX_LOCAL_USAGES)
                    loc.usages[loc.usage_count++] = val;
            } else if (btag == HID_LOCAL_USAGE_MIN) {
                loc.usage_min = val;
                loc.has_range = 1u;
            } else if (btag == HID_LOCAL_USAGE_MAX) {
                loc.usage_max = val;
                loc.has_range = 1u;
            }
        } else if (btype == HID_ITEM_TYPE_MAIN) {
            uint32_t mflags = read_le_uint(data, sz);
            if (btag == HID_MAIN_INPUT)
                parse_input_item(out, &g, &loc, mflags);
            else if (btag == HID_MAIN_OUTPUT)
                parse_output_item(out, &g, &loc, mflags);
            hid_memzero(&loc, (uint32_t)sizeof(loc));
        }
    }

    for (uint8_t i = 0u; i < out->report_count; i++)
        out->cap_flags |= out->reports[i].kinds;

    if (out->cap_flags == 0u)
        return -1;

    out->valid = 1u;
    return 0;
}

void hid_init_boot_keyboard(hid_device_caps_t *out)
{
    if (!out)
        return;
    hid_memzero(out, (uint32_t)sizeof(*out));
    out->valid        = 1u;
    out->is_boot      = 1u;
    out->cap_flags    = HID_CAP_KEYBOARD | HID_CAP_BOOT_FALLBACK;
    out->report_count = 1u;

    hid_input_report_t *r = &out->reports[0];
    r->kinds                = HID_CAP_KEYBOARD;
    r->total_bits           = 64u;
    r->has_mod_bits         = 1u;
    r->mod_bit_offset       = 0u;
    r->key_array_count      = 6u;
    r->key_array_bit_offset = 16u;
}

void hid_init_boot_mouse(hid_device_caps_t *out)
{
    if (!out)
        return;
    hid_memzero(out, (uint32_t)sizeof(*out));
    out->valid        = 1u;
    out->is_boot      = 1u;
    out->cap_flags    = HID_CAP_MOUSE_REL | HID_CAP_BOOT_FALLBACK;
    out->report_count = 1u;

    hid_input_report_t *r = &out->reports[0];
    r->kinds        = HID_CAP_MOUSE_REL;
    r->total_bits   = 24u;
    r->button_count = 3u;
    r->button_bit_offset[0] = 0u;
    r->button_bit_offset[1] = 1u;
    r->button_bit_offset[2] = 2u;

    r->rel_x.present = 1u; r->rel_x.bit_offset = 8u;  r->rel_x.bit_size = 8u;
    r->rel_x.is_signed = 1u; r->rel_x.logical_min = -127; r->rel_x.logical_max = 127;
    r->rel_y.present = 1u; r->rel_y.bit_offset = 16u; r->rel_y.bit_size = 8u;
    r->rel_y.is_signed = 1u; r->rel_y.logical_min = -127; r->rel_y.logical_max = 127;
    r->wheel_v.present = 1u; r->wheel_v.bit_offset = 24u; r->wheel_v.bit_size = 8u;
    r->wheel_v.is_signed = 1u; r->wheel_v.logical_min = -127; r->wheel_v.logical_max = 127;
}

void hid_input_state_init(hid_input_state_t *st, const hid_device_caps_t *caps,
                          uint16_t screen_w, uint16_t screen_h)
{
    if (!st)
        return;
    hid_memzero(st, (uint32_t)sizeof(*st));
    if (caps)
        st->caps = *caps;
    st->screen_w = screen_w ? screen_w : 640u;
    st->screen_h = screen_h ? screen_h : 480u;
}

static uint32_t read_bits_u(const uint8_t *buf, uint16_t buf_len, uint16_t bit_off, uint8_t nbits)
{
    if (nbits == 0u || nbits > 32u)
        return 0u;
    uint32_t end_bit = (uint32_t)bit_off + nbits;
    if (end_bit > (uint32_t)buf_len * 8u)
        return 0u;

    uint32_t v = 0u;
    for (uint8_t i = 0u; i < nbits; i++) {
        uint16_t b   = (uint16_t)(bit_off + i);
        uint32_t bit = (buf[b >> 3] >> (b & 7u)) & 1u;
        v |= (bit << i);
    }
    return v;
}

static int32_t read_field_val(const uint8_t *buf, uint16_t buf_len, const hid_field_t *f)
{
    if (!f->present || ((uint32_t)f->bit_offset + f->bit_size) > (uint32_t)buf_len * 8u)
        return 0;
    uint32_t u = read_bits_u(buf, buf_len, f->bit_offset, f->bit_size);
    if (f->is_signed && f->bit_size < 32u) {
        uint32_t sign_bit = 1u << (f->bit_size - 1u);
        if (u & sign_bit)
            u |= ~(sign_bit - 1u);
    }
    return (int32_t)u;
}

static uint16_t scale_abs_axis(int32_t val, int32_t lmin, int32_t lmax, uint16_t target_dim)
{
    if (target_dim <= 1u || lmax <= lmin)
        return 0u;
    if (val <= lmin)
        return 0u;
    if (val >= lmax)
        return (uint16_t)(target_dim - 1u);

    uint32_t num = (uint32_t)(val - lmin);
    uint32_t den = (uint32_t)(lmax - lmin);
    uint32_t dst = (uint32_t)(target_dim - 1u);
    while (den > 65535u || num > 65535u) {
        num >>= 1;
        den >>= 1;
    }
    return den ? (uint16_t)((num * dst) / den) : 0u;
}

/* USB HID Usage Page 0x07 (0x00..0x67) -> Apple ADB/Mac virtual keycode */
static const uint8_t k_hid_to_mac_vk[0x68] = {
    0xFF, 0xFF, 0xFF, 0xFF,
    0x00, 0x0B, 0x08, 0x02, 0x0E, 0x03, 0x05, 0x04, /* 0x04..0x0B: A B C D E F G H */
    0x22, 0x26, 0x28, 0x25, 0x2E, 0x2D, 0x1F, 0x23, /* 0x0C..0x13: I J K L M N O P */
    0x0C, 0x0F, 0x01, 0x11, 0x20, 0x09, 0x0D, 0x07, /* 0x14..0x1B: Q R S T U V W X */
    0x10, 0x06, 0x12, 0x13, 0x14, 0x15, 0x17, 0x16, /* 0x1C..0x23: Y Z 1 2 3 4 5 6 */
    0x1A, 0x1C, 0x19, 0x1D, 0x24, 0x35, 0x33, 0x30, /* 0x24..0x2B: 7 8 9 0 Ret Esc BS Tab */
    0x31, 0x1B, 0x18, 0x21, 0x1E, 0x2A, 0x2A, 0x29, /* 0x2C..0x33: Spc - = [ ] \ # ; */
    0x27, 0x32, 0x2B, 0x2F, 0x2C, 0x39, 0x7A, 0x78, /* 0x34..0x3B: ' ` , . / Caps F1 F2 */
    0x63, 0x76, 0x60, 0x61, 0x62, 0x64, 0x65, 0x6D, /* 0x3C..0x43: F3..F10 */
    0x67, 0x6F, 0x69, 0x6B, 0x71, 0x72, 0x73, 0x74, /* 0x44..0x4B: F11..F15 Ins Home PgUp */
    0x75, 0x77, 0x79, 0x7C, 0x7B, 0x7D, 0x7E, 0x47, /* 0x4C..0x53: Del End PgDn R L D U Clear */
    0x4B, 0x43, 0x4E, 0x45, 0x4C, 0x53, 0x54, 0x55, /* 0x54..0x5B: KP / * - + Ent 1 2 3 */
    0x56, 0x57, 0x58, 0x59, 0x5B, 0x5C, 0x52, 0x41, /* 0x5C..0x63: KP 4 5 6 7 8 9 0 . */
    0x0A, 0xFF, 0x7F, 0x51                          /* 0x64..0x67: NUBS App Pwr KP= */
};

uint8_t usb_hid_usage_to_mac_vk(uint8_t usage)
{
    if (usage < (uint8_t)sizeof(k_hid_to_mac_vk))
        return k_hid_to_mac_vk[usage];
    switch (usage) {
    case 0xE0u: case 0xE4u: return 0x3Bu; /* Control */
    case 0xE1u: case 0xE5u: return 0x38u; /* Shift */
    case 0xE2u: case 0xE6u: return 0x3Au; /* Option */
    case 0xE3u: case 0xE7u: return 0x37u; /* Command */
    default: return 0xFFu;
    }
}

uint8_t usb_hid_mac_ascii(uint8_t usage, uint8_t mods)
{
    uint8_t shift = (mods & 0x22u) != 0u;
    uint8_t ctrl  = (mods & 0x11u) != 0u;

    if (usage >= 0x04u && usage <= 0x1Du) {
        if (ctrl)
            return (uint8_t)(usage - 0x03u); /* ^A .. ^Z */
        return (uint8_t)((shift ? 'A' : 'a') + (usage - 0x04u));
    }

    if (usage >= 0x1Eu && usage <= 0x27u) {
        static const uint8_t k_num_unshifted[10] = { '1','2','3','4','5','6','7','8','9','0' };
        static const uint8_t k_num_shifted[10]   = { '!','@','#','$','%','^','&','*','(',')' };
        uint8_t idx = (uint8_t)(usage - 0x1Eu);
        return shift ? k_num_shifted[idx] : k_num_unshifted[idx];
    }

    switch (usage) {
    case 0x28u: return 0x0Du; /* Return */
    case 0x29u: return 0x1Bu; /* Escape */
    case 0x2Au: return 0x08u; /* Backspace */
    case 0x2Bu: return 0x09u; /* Tab */
    case 0x2Cu: return ' ';
    case 0x2Du: return shift ? '_' : '-';
    case 0x2Eu: return shift ? '+' : '=';
    case 0x2Fu: return shift ? '{' : '[';
    case 0x30u: return shift ? '}' : ']';
    case 0x31u:
    case 0x32u: return shift ? '|' : '\\';
    case 0x33u: return shift ? ':' : ';';
    case 0x34u: return shift ? '"' : '\'';
    case 0x35u: return shift ? '~' : '`';
    case 0x36u: return shift ? '<' : ',';
    case 0x37u: return shift ? '>' : '.';
    case 0x38u: return shift ? '?' : '/';
    case 0x4Cu: return 0x7Fu; /* Forward Delete */
    case 0x4Fu: return 0x1Du; /* Right Arrow */
    case 0x50u: return 0x1Cu; /* Left Arrow */
    case 0x51u: return 0x1Fu; /* Down Arrow */
    case 0x52u: return 0x1Eu; /* Up Arrow */
    case 0x58u: return 0x03u; /* Keypad Enter (ETX on Mac) */
    default:    return 0x00u;
    }
}

static void emit_evt(usb_hid_mac_evt_t *out, uint32_t max_out, uint32_t *cnt, const usb_hid_mac_evt_t *e)
{
    if (*cnt < max_out)
        out[(*cnt)++] = *e;
}

static int arr_contains(const uint8_t *arr, uint8_t cnt, uint8_t v)
{
    for (uint8_t i = 0u; i < cnt; i++) {
        if (arr[i] == v)
            return 1;
    }
    return 0;
}

static void arr_add_unique(uint8_t *arr, uint8_t *cnt, uint8_t u)
{
    if (u < 0x04u || *cnt >= HID_MAX_ACTIVE_KEYS)
        return;
    if (!arr_contains(arr, *cnt, u))
        arr[(*cnt)++] = u;
}

uint32_t usb_hid_decode_report(hid_input_state_t *st,
                               const uint8_t *report,
                               uint16_t len,
                               usb_hid_mac_evt_t *out_events,
                               uint32_t max_events)
{
    if (!st || !st->caps.valid || !report || len == 0u || !out_events || max_events == 0u)
        return 0u;

    uint8_t rid = st->caps.has_report_ids ? report[0] : 0u;
    const hid_input_report_t *rep = 0;
    for (uint8_t i = 0u; i < st->caps.report_count; i++) {
        if (st->caps.reports[i].report_id == rid) {
            rep = &st->caps.reports[i];
            break;
        }
    }
    if (!rep)
        return 0u;

    uint32_t ev_cnt = 0u;

    if (rep->kinds & HID_CAP_KEYBOARD) {
        uint8_t new_mods = 0u;
        if (rep->has_mod_bits)
            new_mods = (uint8_t)read_bits_u(report, len, rep->mod_bit_offset, 8u);

        uint8_t new_keys[HID_MAX_ACTIVE_KEYS];
        uint8_t new_cnt = 0u;
        int phantom = 0;

        if (rep->key_array_count > 0u) {
            uint8_t err_cnt = 0u;
            for (uint8_t i = 0u; i < rep->key_array_count; i++) {
                uint8_t u = (uint8_t)read_bits_u(report, len,
                                (uint16_t)(rep->key_array_bit_offset + (uint16_t)i * 8u), 8u);
                if (u == 0x01u)
                    err_cnt++;
                else if (u >= 0x04u)
                    arr_add_unique(new_keys, &new_cnt, u);
            }
            if (err_cnt > 0u && err_cnt == rep->key_array_count)
                phantom = 1;
        }

        if (rep->nkro_present) {
            for (uint16_t i = 0u; i < rep->nkro_bit_count; i++) {
                if (read_bits_u(report, len, (uint16_t)(rep->nkro_bit_offset + i), 1u)) {
                    uint16_t u = (uint16_t)(rep->nkro_usage_min + i);
                    if (u <= 0xFFu)
                        arr_add_unique(new_keys, &new_cnt, (uint8_t)u);
                }
            }
        }

        if (!phantom) {
            uint8_t prev_mods = st->active_mods;
            uint8_t mod_diff  = (uint8_t)(prev_mods ^ new_mods);

            /* Modifier presses before key presses so ascii uses latest shift state */
            for (uint8_t b = 0u; b < 8u; b++) {
                if (mod_diff & (1u << b)) {
                    uint8_t is_down = (new_mods & (1u << b)) ? 1u : 0u;
                    uint8_t u       = (uint8_t)(0xE0u + b);
                    uint8_t vk      = usb_hid_usage_to_mac_vk(u);
                    if (vk != 0xFFu) {
                        usb_hid_mac_evt_t e;
                        hid_memzero(&e, (uint32_t)sizeof(e));
                        e.type   = USB_HID_EVT_KEY;
                        e.down   = is_down;
                        e.usage  = u;
                        e.mac_vk = vk;
                        e.mods   = new_mods;
                        e.is_mod = 1u;
                        emit_evt(out_events, max_events, &ev_cnt, &e);
                    }
                }
            }

            /* Key releases */
            for (uint8_t i = 0u; i < st->active_key_count; i++) {
                uint8_t u = st->active_keys[i];
                if (!arr_contains(new_keys, new_cnt, u)) {
                    uint8_t vk = usb_hid_usage_to_mac_vk(u);
                    if (vk != 0xFFu) {
                        usb_hid_mac_evt_t e;
                        hid_memzero(&e, (uint32_t)sizeof(e));
                        e.type   = USB_HID_EVT_KEY;
                        e.down   = 0u;
                        e.usage  = u;
                        e.mac_vk = vk;
                        e.ascii  = usb_hid_mac_ascii(u, new_mods);
                        e.mods   = new_mods;
                        emit_evt(out_events, max_events, &ev_cnt, &e);
                    }
                }
            }

            /* Key presses */
            for (uint8_t i = 0u; i < new_cnt; i++) {
                uint8_t u = new_keys[i];
                if (!arr_contains(st->active_keys, st->active_key_count, u)) {
                    uint8_t vk = usb_hid_usage_to_mac_vk(u);
                    if (vk != 0xFFu) {
                        usb_hid_mac_evt_t e;
                        hid_memzero(&e, (uint32_t)sizeof(e));
                        e.type   = USB_HID_EVT_KEY;
                        e.down   = 1u;
                        e.usage  = u;
                        e.mac_vk = vk;
                        e.ascii  = usb_hid_mac_ascii(u, new_mods);
                        e.mods   = new_mods;
                        emit_evt(out_events, max_events, &ev_cnt, &e);
                    }
                }
            }

            st->active_mods      = new_mods;
            st->active_key_count = new_cnt;
            for (uint8_t i = 0u; i < new_cnt; i++)
                st->active_keys[i] = new_keys[i];
        }
    }

    if (rep->kinds & (HID_CAP_MOUSE_REL | HID_CAP_TABLET_ABS)) {
        uint8_t btns = 0u;
        for (uint8_t b = 0u; b < rep->button_count && b < 8u; b++) {
            if (read_bits_u(report, len, rep->button_bit_offset[b], 1u))
                btns |= (uint8_t)(1u << b);
        }
        if (rep->tip_switch.present && read_field_val(report, len, &rep->tip_switch) != 0)
            btns |= 1u;

        usb_hid_mac_evt_t e;
        hid_memzero(&e, (uint32_t)sizeof(e));
        e.type        = USB_HID_EVT_MOUSE;
        e.buttons     = btns;
        e.has_buttons = (btns != st->last_buttons) ? 1u : 0u;

        if ((rep->kinds & HID_CAP_TABLET_ABS) && rep->abs_x.present && rep->abs_y.present) {
            int32_t ax = read_field_val(report, len, &rep->abs_x);
            int32_t ay = read_field_val(report, len, &rep->abs_y);
            e.is_abs     = 1u;
            e.dx         = (int16_t)scale_abs_axis(ax, rep->abs_x.logical_min, rep->abs_x.logical_max, st->screen_w);
            e.dy         = (int16_t)scale_abs_axis(ay, rep->abs_y.logical_min, rep->abs_y.logical_max, st->screen_h);
            e.has_motion = 1u;
        } else {
            e.dx = (int16_t)read_field_val(report, len, &rep->rel_x);
            e.dy = (int16_t)read_field_val(report, len, &rep->rel_y);
            e.wheel_v = (int16_t)read_field_val(report, len, &rep->wheel_v);
            e.has_motion = (e.dx != 0 || e.dy != 0) ? 1u : 0u;
        }

        if (e.has_motion || e.has_buttons || e.wheel_v != 0) {
            st->last_buttons = btns;
            emit_evt(out_events, max_events, &ev_cnt, &e);
        }
    }

    return ev_cnt;
}
