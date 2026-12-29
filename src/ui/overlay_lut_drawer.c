#include "zvp_ui_internal.h"
#include "zvp_lut_thumb.h"
#include <stdio.h>
#include <string.h>

enum {
    ZVP_DRW_BRAND_COUNT    = 7,
    ZVP_DRW_FINE_COUNT     = 9,
    ZVP_DRW_RULER_W        = 400,
    ZVP_DRW_RULER_CENTER_X = 200,
    ZVP_DRW_RULER_MAX_TICKS = 25,
    ZVP_DRW_RULER_PEEK_DX  = 6,
    ZVP_DRW_TOP_COUNT      = ZVP_DRW_BRAND_COUNT + 3, /* back, favourites, brands, SD */
    ZVP_DRW_BOTTOM_Y       = 318,
    ZVP_DRW_CARD_W         = 108,
    ZVP_DRW_THUMBS         = 48, /* cards beyond this keep a plain tile */
};

#define DRW_YELLOW  lv_color_hex(0xFFDD00)
#define DRW_GREY    lv_color_hex(0x333333)
#define DRW_OPA     0x88
#define ICO_BACK    "\xEE\x84\x84"
#define ICO_STAR    "\xEE\x84\x86"
#define ICO_STARRED "\xEE\x84\x87"

typedef struct zvp_lut_drawer_ctx {
    lv_obj_t *backdrop;

    /* Category bar (0, 0, 640, 52): back, favourites, brands, SD */
    lv_obj_t *top_bar;
    lv_obj_t *btn_top[ZVP_DRW_TOP_COUNT];

    /* Cards (0, 318, 640, 110): "Original" fixed on the left, the rest scroll sideways */
    lv_obj_t *left_panel;
    lv_obj_t *list;
    lv_obj_t *row_btns[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *row_imgs[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *row_names[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *row_favs[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *row_badges[ZVP_LUT_NUM_SLOTS];
    lv_obj_t *btn_off;
    lv_obj_t *lbl_off_txt;

    /* Name + favourite pill, and the Adjust / Done pill */
    lv_obj_t *btn_fav_float;
    lv_obj_t *lbl_fav_ico;
    lv_obj_t *lbl_fav_txt;
    lv_obj_t *btn_adj;
    lv_obj_t *lbl_adj;

    /* Adjust panel, same place as the cards: ruler (y=318) over the 9 parameters (y=360) */
    lv_obj_t *fine_dock;
    lv_obj_t *fine_btns[ZVP_DRW_FINE_COUNT];
    lv_obj_t *fine_pills[ZVP_DRW_FINE_COUNT];
    lv_obj_t *fine_vals[ZVP_DRW_FINE_COUNT];
    lv_obj_t *ruler_bar;
    lv_obj_t *btn_single_rst;
    lv_obj_t *lbl_ruler_name;
    lv_obj_t *lbl_ruler_val;
    lv_obj_t *ruler_track;
    lv_obj_t *ruler_ticks[ZVP_DRW_RULER_MAX_TICKS];
    lv_obj_t *ruler_def_dot;
    lv_obj_t *ruler_ptr;
    lv_obj_t *soft_box;
    lv_obj_t *soft_btns[3];
    lv_obj_t *btn_group_rst;
    lv_obj_t *lbl_group_rst_txt;

    /* 状态变量 */
    uint8_t           cat;            /* ZVP_LUT_CAT_FAV .. ZVP_LUT_CAT_OTHER */
    uint8_t           last_brand_cat; /* 1..7 */
    uint8_t           visible_count;
    uint8_t           row_slots[ZVP_LUT_NUM_SLOTS];
    bool              sd_mode;
    uint8_t           sd_count;
    bool              sd_has_card_files;
    zvp_lut_sd_item_t sd_items[ZVP_LUT_SD_MAX_ITEMS];

    bool              ruler_open;
    bool              peeking;
    zvp_lut_param_t   fine_param;

    /* 差量刷新缓存，避免重复标脏 */
    bool              ruler_cache_valid;
    uint32_t          ruler_cache_sel;
    zvp_lut_param_t   ruler_cache_param;
    int               ruler_cache_cur;
    int               ruler_cache_def;
    bool              ruler_cache_mod;

    /* 刻度条拖动状态 */
    bool              drag_active;
    bool              drag_moved;
    int16_t           drag_start_x;
    int               drag_start_val;
    int               drag_px_per_step;
    bool              drag_preview_pending;
    int               drag_pending_val;
    zvp_lut_param_t   drag_pending_param;
    uint32_t          drag_pending_sel;
    uint64_t          drag_last_commit_ms;
} zvp_lut_drawer_ctx_t;

static zvp_lut_drawer_ctx_t s_drw;

/* Card pictures: palette + indices, as LVGL wants I8 images. Slot 0 of the pool is "Original". */
static struct {
    uint8_t        data[256 * 4 + ZVP_THUMB_W * ZVP_THUMB_H];
    lv_image_dsc_t dsc;
    uint8_t        slot; /* LUT it shows, 0 = none yet */
} s_thumb[ZVP_DRW_THUMBS + 1];

static const char *const k_param_names[ZVP_DRW_FINE_COUNT] = {
    ZVP_ES("Fuerza", ZVP_TR("强度", "Str", "Mức", "強さ", "แรง", "Kuat", "強度")),
    ZVP_ES("Contr.", ZVP_TR("对比", "Con", "TP", "コントラスト", "คอน", "Kon", "對比")),
    ZVP_ES("Luces", ZVP_TR("高光", "Hi", "Sáng", "ハイライト", "สว่าง", "Hi", "高光")),
    ZVP_ES("Sombras", ZVP_TR("阴影", "Shd", "Tối", "シャドウ", "เงา", "Byg", "陰影")),
    ZVP_ES("Fade", ZVP_TR("褪色", "Fade", "Phai", "フェード", "เฟด", "Pudar", "褪色")),
    ZVP_ES("Color", ZVP_TR("饱和", "Sat", "BH", "彩度", "สี", "Sat", "飽和")),
    ZVP_ES("Nitidez", ZVP_TR("锐度", "Shp", "Nét", "シャープ", "คม", "Tajam", "銳度")),
    ZVP_ES("Grano", ZVP_TR("颗粒", "Grn", "Hạt", "粒子", "เกรน", "Grain", "顆粒")),
    ZVP_ES("Difus.", ZVP_TR("黑柔", "Mist", "Sương", "ミスト", "มิสต์", "Kabut", "黑柔")),
};

/* Small text: Inter 16 in the Spanish build, the language's own 18 px font otherwise. */
#ifdef ZVP_UI_ES
#define DRW_FONT_SMALL (&zvp_font_home16)
#else
#define DRW_FONT_SMALL (&zvp_font_zh18)
#endif

static uint8_t lut_slot_category(const zvp_lut_ctx_t *lut, uint32_t slot)
{
    if (!lut || slot == 0u || slot >= lut->num_slots) {
        return ZVP_LUT_CAT_SONY;
    }
    const char *id = lut->look_ids[slot];
    if (strncmp(id, "fuji-", 5) == 0) {
        return ZVP_LUT_CAT_FUJI;
    }
    if (strncmp(id, "ricoh-", 6) == 0) {
        return ZVP_LUT_CAT_RICOH;
    }
    if (strncmp(id, "g9m2-", 5) == 0 || strncmp(id, "lumix-", 6) == 0 || strncmp(id, "pana-", 5) == 0) {
        return ZVP_LUT_CAT_LUMIX;
    }
    if (strncmp(id, "hassel", 6) == 0 || strncmp(id, "hn-", 3) == 0 || strncmp(id, "leica-", 6) == 0) {
        return ZVP_LUT_CAT_HASSEL_LEICA;
    }
    if (strncmp(id, "arri-", 5) == 0 || strncmp(id, "slog3-", 6) == 0 ||
        strncmp(id, "red-", 4) == 0 || strncmp(id, "cineon-", 7) == 0 ||
        strncmp(id, "kodak-", 6) == 0) {
        return ZVP_LUT_CAT_CINEMA;
    }
    if (strncmp(id, "zve10m2-", 8) == 0 || strncmp(id, "zv1m2-", 6) == 0 || strncmp(id, "sony-", 5) == 0) {
        return ZVP_LUT_CAT_SONY;
    }
    return ZVP_LUT_CAT_OTHER;
}

static void rebuild_visible_rows(const zvp_lut_ctx_t *lut)
{
    if (!lut) return;
    uint32_t nslots = (lut->num_slots > 0u && lut->num_slots <= ZVP_LUT_NUM_SLOTS)
                          ? lut->num_slots
                          : 1u;
    if (s_drw.cat >= ZVP_LUT_CAT_COUNT) {
        s_drw.cat = ZVP_LUT_CAT_SONY;
    }
    uint8_t cnt = 0u;
    if (s_drw.cat == ZVP_LUT_CAT_FAV) {
        for (uint32_t s = 1u; s < nslots && cnt < ZVP_LUT_NUM_SLOTS; s++) {
            if (zvp_lut_is_favorite(lut, s)) {
                s_drw.row_slots[cnt++] = (uint8_t)s;
            }
        }
        if (cnt == 0u) {
            s_drw.row_slots[cnt++] = 0xFFu;
        }
        s_drw.visible_count = cnt;
        return;
    }
    for (uint32_t s = 1u; s < nslots && cnt < ZVP_LUT_NUM_SLOTS; s++) {
        if (lut_slot_category(lut, s) == s_drw.cat) {
            s_drw.row_slots[cnt++] = (uint8_t)s;
        }
    }
    if (cnt == 0u) {
        for (uint32_t s = 1u; s < nslots && cnt < ZVP_LUT_NUM_SLOTS; s++) {
            s_drw.row_slots[cnt++] = (uint8_t)s;
        }
    }
    s_drw.visible_count = cnt;
}

static int find_row_for_slot(uint32_t slot)
{
    if (slot == 0u) return -1;
    for (uint32_t r = 0u; r < s_drw.visible_count; r++) {
        if (s_drw.row_slots[r] == slot) {
            return (int)r;
        }
    }
    return -1;
}

static uint32_t sd_visible_rows(void)
{
    if (!s_drw.sd_mode) return 0u;
    if (!s_drw.sd_has_card_files) {
        return (s_drw.sd_count > 0u) ? (uint32_t)(s_drw.sd_count + 1u) : 1u;
    }
    return s_drw.sd_count;
}

static int param_default_bound_val(const zvp_lut_ctx_t *lut, uint32_t sel, zvp_lut_param_t p)
{
    if (!lut || sel == 0u || sel >= lut->num_slots) return 0;
    const zvp_lut_adjust_t *d = &lut->default_adjust[sel];
    switch (p) {
        case ZVP_LUT_PARAM_STRENGTH:   return (int)d->strength10;
        case ZVP_LUT_PARAM_CONTRAST:   return (int)d->contrast;
        case ZVP_LUT_PARAM_HIGHLIGHTS: return (int)d->highlights;
        case ZVP_LUT_PARAM_SHADOWS:    return (int)d->shadows;
        case ZVP_LUT_PARAM_FADE:       return (int)d->fade;
        case ZVP_LUT_PARAM_SATURATION: return (int)d->saturation;
        case ZVP_LUT_PARAM_SHARPNESS:  return 0;
        case ZVP_LUT_PARAM_GRAIN:      return 0;
        case ZVP_LUT_PARAM_SOFT:       return 0;
        default:                       return 0;
    }
}

static void format_param_val_text(zvp_lut_param_t p, int val, char *out, size_t cap)
{
    switch (p) {
        case ZVP_LUT_PARAM_STRENGTH:
            snprintf(out, cap, "%u", (unsigned)((val < 0) ? 0 : val) * 10u);
            break;
        case ZVP_LUT_PARAM_FADE:
        case ZVP_LUT_PARAM_GRAIN:
        case ZVP_LUT_PARAM_SOFT:
            snprintf(out, cap, "%u", (unsigned)((val < 0) ? 0 : val));
            break;
        case ZVP_LUT_PARAM_CONTRAST:
        case ZVP_LUT_PARAM_HIGHLIGHTS:
        case ZVP_LUT_PARAM_SHADOWS:
        case ZVP_LUT_PARAM_SATURATION:
        case ZVP_LUT_PARAM_SHARPNESS:
            if (val == 0) {
                snprintf(out, cap, "0");
            } else {
                snprintf(out, cap, "%+d", val);
            }
            break;
        default:
            snprintf(out, cap, "0");
            break;
    }
}

static void format_param_dock_text(const zvp_lut_ctx_t *lut, uint32_t sel, zvp_lut_param_t p, char *out, size_t cap)
{
    const zvp_lut_adjust_t *adj = &lut->adjust[sel];
    switch (p) {
        case ZVP_LUT_PARAM_STRENGTH:   format_param_val_text(p, (int)adj->strength10, out, cap); break;
        case ZVP_LUT_PARAM_CONTRAST:   format_param_val_text(p, (int)adj->contrast, out, cap);   break;
        case ZVP_LUT_PARAM_HIGHLIGHTS: format_param_val_text(p, (int)adj->highlights, out, cap); break;
        case ZVP_LUT_PARAM_SHADOWS:    format_param_val_text(p, (int)adj->shadows, out, cap);    break;
        case ZVP_LUT_PARAM_FADE:       format_param_val_text(p, (int)adj->fade, out, cap);       break;
        case ZVP_LUT_PARAM_SATURATION: format_param_val_text(p, (int)adj->saturation, out, cap); break;
        case ZVP_LUT_PARAM_SHARPNESS:  format_param_val_text(p, (int)lut->sharpness[sel], out, cap); break;
        case ZVP_LUT_PARAM_GRAIN:      format_param_val_text(p, (int)lut->grain[sel], out, cap); break;
        case ZVP_LUT_PARAM_SOFT:       format_param_val_text(p, (int)lut->soft[sel], out, cap);  break;
        default: snprintf(out, cap, "0"); break;
    }
}

static void format_param_ruler_text(const zvp_lut_ctx_t *lut, uint32_t sel, zvp_lut_param_t p, char *out, size_t cap)
{
    if (p == ZVP_LUT_PARAM_SOFT) {
        uint8_t sv = lut->soft[sel];
        if (sv == 1u) snprintf(out, cap, "%s", ZVP_ES("Suave", ZVP_TR("柔边", "Soft", "Mềm", "ソフト", "นุ่ม", "Lembut", "柔邊")));
        else if (sv == 2u) snprintf(out, cap, "%s", ZVP_ES("Niebla", ZVP_TR("黑柔", "Mist", "Sương", "ミスト", "มิสต์", "Kabut", "黑柔")));
        else snprintf(out, cap, "%s", ZVP_ES("No", ZVP_TR("原生", "Orig", "Gốc", "標準", "เดิม", "Asli", "原生")));
        return;
    }
    format_param_dock_text(lut, sel, p, out, cap);
}

/* Pill style shared by the whole drawer: grey + yellow text when selected, clear otherwise. */
static void set_pill_selected(lv_obj_t *btn, bool selected)
{
    zvp_ui_set_bg_opa_if_changed(btn, selected ? LV_OPA_COVER : LV_OPA_TRANSP);
    zvp_ui_set_text_color_if_changed(lv_obj_get_child(btn, 0),
                                     selected ? DRW_YELLOW : ZVP_COLOR_WHITE);
}

static void set_obj_hidden(lv_obj_t *obj, bool hide)
{
    zvp_ui_set_hidden_if_changed(obj, hide);
}

static lv_obj_t *drw_btn(lv_obj_t *parent, int32_t w, int32_t h, lv_color_t bg, lv_opa_t opa,
                         lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(parent);
    zvp_ui_style_frameless_item(b);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_opa(b, opa, 0);
    /* The focus ring is for the physical keys; a finger should not leave it behind. */
    lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICK_FOCUSABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

static lv_obj_t *drw_box(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
                         lv_color_t bg, lv_opa_t opa)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static void thumb_fill(uint32_t pool, const zvp_lut_slot_packet_t *pkt)
{
    uint8_t *d = s_thumb[pool].data;
    zvp_lut_thumb_palette(pkt, d);
    memcpy(d + 256 * 4, g_zvp_thumb_idx, sizeof(g_zvp_thumb_idx));
    s_thumb[pool].dsc = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_I8,
                   .w = ZVP_THUMB_W, .h = ZVP_THUMB_H, .stride = ZVP_THUMB_W},
        .data_size = sizeof(s_thumb[pool].data),
        .data = d,
    };
    lv_image_cache_drop(&s_thumb[pool].dsc);
}

/* One card per frame, only the ones on screen: about 40k float operations each, without an FPU. */
static void thumbs_step(const zvp_lut_ctx_t *lut)
{
    if (s_drw.sd_mode || s_drw.ruler_open) return;
    int32_t sx = lv_obj_get_scroll_x(s_drw.list);
    uint32_t first = sx > 0 ? (uint32_t)(sx / ZVP_DRW_CARD_W) : 0u;
    for (uint32_t r = first; r < first + 6u && r < s_drw.visible_count && r < ZVP_DRW_THUMBS; ++r) {
        uint8_t slot = s_drw.row_slots[r];
        static zvp_lut_slot_packet_t pkt;
        if (slot == 0xFFu || s_thumb[r + 1u].slot == slot) continue;
        if (!zvp_lut_get_base_slot_packet(lut, slot, &pkt)) return;
        thumb_fill(r + 1u, &pkt);
        s_thumb[r + 1u].slot = slot;
        lv_image_set_src(s_drw.row_imgs[r], &s_thumb[r + 1u].dsc);
        lv_obj_invalidate(s_drw.row_imgs[r]);
        return;
    }
}

static void update_ruler_visual(const zvp_runtime_t *rt)
{
    if (!rt || !s_drw.ruler_bar || !s_drw.ruler_open ||
        s_drw.sd_mode || rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) {
        return;
    }

    uint32_t sel = rt->lut.active_sel;
    zvp_lut_param_t p = ((uint32_t)s_drw.fine_param < ZVP_DRW_FINE_COUNT)
                            ? s_drw.fine_param
                            : ZVP_LUT_PARAM_STRENGTH;
    bool pending_match = (s_drw.drag_preview_pending &&
                          s_drw.drag_pending_sel == sel &&
                          s_drw.drag_pending_param == p &&
                          p != ZVP_LUT_PARAM_SOFT);
    char vbuf[16];
    if (pending_match) {
        format_param_val_text(p, s_drw.drag_pending_val, vbuf, sizeof(vbuf));
    } else {
        format_param_ruler_text(&rt->lut, sel, p, vbuf, sizeof(vbuf));
    }
    zvp_ui_set_label_if_changed(s_drw.lbl_ruler_name, k_param_names[p]);
    zvp_ui_set_label_if_changed(s_drw.lbl_ruler_val, vbuf);

    int cur = 0, lo = 0, hi = 1, zero_meta = 0;
    bool bipolar = false;
    bool has_bounds = (p != ZVP_LUT_PARAM_SOFT &&
                       zvp_lut_get_param_bounds(&rt->lut, p, &cur, &lo, &hi, &zero_meta, &bipolar) == 0 &&
                       hi > lo);
    if (pending_match && has_bounds) {
        cur = s_drw.drag_pending_val;
    }
    int def_val = param_default_bound_val(&rt->lut, sel, p);
    bool modified = zvp_lut_slot_is_modified(&rt->lut, sel) || (pending_match && cur != def_val);
    zvp_ui_set_text_color_if_changed(s_drw.lbl_group_rst_txt,
                                     modified ? ZVP_COLOR_WHITE : ZVP_COLOR_TEXT_DIS);

    bool is_soft = (p == ZVP_LUT_PARAM_SOFT);
    set_obj_hidden(s_drw.ruler_track, is_soft);
    set_obj_hidden(s_drw.soft_box, !is_soft);
    set_obj_hidden(s_drw.lbl_ruler_val, is_soft); /* the steps already show it */

    if (is_soft) {
        s_drw.ruler_cache_valid = false;
        uint8_t sv = rt->lut.soft[sel];
        for (int i = 0; i < 3; i++) {
            set_pill_selected(s_drw.soft_btns[i], (int)sv == i);
        }
        return;
    }

    if (!has_bounds) {
        return;
    }
    if (s_drw.ruler_cache_valid &&
        s_drw.ruler_cache_sel == sel &&
        s_drw.ruler_cache_param == p &&
        s_drw.ruler_cache_cur == cur &&
        s_drw.ruler_cache_def == def_val &&
        s_drw.ruler_cache_mod == modified) {
        return;
    }
    s_drw.ruler_cache_valid = true;
    s_drw.ruler_cache_sel = sel;
    s_drw.ruler_cache_param = p;
    s_drw.ruler_cache_cur = cur;
    s_drw.ruler_cache_def = def_val;
    s_drw.ruler_cache_mod = modified;

    int total_steps = hi - lo;
    int px_step = (total_steps <= 12) ? 22 : 15;

    uint32_t used = 0u;
    bool def_dot_shown = false;
    for (int v = lo; v <= hi && used < ZVP_DRW_RULER_MAX_TICKS; v++) {
        int32_t tx = ZVP_DRW_RULER_CENTER_X + (v - cur) * px_step;
        if (tx < 2 || tx > (ZVP_DRW_RULER_W - 2)) {
            continue;
        }
        bool is_def = (v == def_val);
        bool is_major = is_def || ((v - ((p == ZVP_LUT_PARAM_STRENGTH) ? 0 : def_val)) % 5 == 0);
        int32_t tw = is_major ? 2 : 1;
        int32_t th = is_major ? 16 : 9;
        lv_obj_t *tk = s_drw.ruler_ticks[used++];
        zvp_ui_set_hidden_if_changed(tk, false);
        zvp_ui_set_pos_if_changed(tk, tx - (tw / 2), 20 - (th / 2));
        zvp_ui_set_size_if_changed(tk, tw, th);
        if (is_def) {
            zvp_ui_set_bg_color_if_changed(tk, ZVP_COLOR_WHITE);
            zvp_ui_set_bg_opa_if_changed(tk, LV_OPA_COVER);
            zvp_ui_set_hidden_if_changed(s_drw.ruler_def_dot, false);
            zvp_ui_set_pos_if_changed(s_drw.ruler_def_dot, tx - 2, 33);
            def_dot_shown = true;
        } else if (is_major) {
            zvp_ui_set_bg_color_if_changed(tk, ZVP_COLOR_WHITE);
            zvp_ui_set_bg_opa_if_changed(tk, 221);
        } else {
            zvp_ui_set_bg_color_if_changed(tk, ZVP_COLOR_TEXT_SUB_B1);
            zvp_ui_set_bg_opa_if_changed(tk, 136);
        }
    }
    while (used < ZVP_DRW_RULER_MAX_TICKS) {
        zvp_ui_set_hidden_if_changed(s_drw.ruler_ticks[used++], true);
    }
    if (!def_dot_shown) {
        zvp_ui_set_hidden_if_changed(s_drw.ruler_def_dot, true);
    }
}

void zvp_ui_lut_trigger_preview_slot(zvp_runtime_t *rt, uint32_t sel, bool flush_now, const char *src)
{
    if (!rt || sel >= rt->lut.num_slots) return;
    int rc = 0;
#if ZVP_FEAT_PALETTE
    if (!zvp_palette_is_neutral(&rt->palette)) {
        uint32_t prev_sel = rt->lut.active_sel;
        rt->lut.active_sel = sel;
        zvp_palette_mark_dirty(&rt->palette);
        rc = zvp_runtime_sync_palette(zvp_monotonic_ms(), true);
        if (rc != 0) {
            rt->lut.active_sel = prev_sel;
        } else {
            rt->lut.cfg_dirty = true;
            if (flush_now) {
                (void)zvp_lut_flush_pending_cfg(&rt->lut);
            }
        }
    } else {
        rc = zvp_lut_select_slot(&rt->lut, sel, flush_now, true);
    }
#else
    rc = zvp_lut_select_slot(&rt->lut, sel, flush_now, true);
#endif
    if (rc == 0 && sel > 0u) {
        rt->lut_last_nonzero_sel = sel;
    }
    rt->lut_cfg_dirty_ms = (rc == 0 && !flush_now) ? zvp_monotonic_ms() : 0u;
    zvp_logf("[lut] ui preview slot=%u (%s) rc=%d hook=%d view=%d flush=%d src=%s",
             (unsigned)sel, rt->lut.look_names[sel], rc,
             rt->lut.hook_installed ? 1 : 0, rt->lut.last_preview.rc,
             flush_now ? 1 : 0, src ? src : "?");
    zvp_ui_sync_overlay(&rt->ui);
}

static void close_drawer(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    zvp_input_set_lut_drawer_open(&rt->input, false);
    s_drw.peeking = false;
    (void)zvp_lut_flush_pending_cfg(&rt->lut);
    rt->lut_cfg_dirty_ms = 0u;
    if (rt->lvgl.initialized && rt->lvgl.indev_touch) {
        lv_indev_reset(rt->lvgl.indev_touch, NULL);
    }
    zvp_logf("[lut] drawer close src=%s", src ? src : "?");
    zvp_ui_sync_overlay(&rt->ui);
}

static void toggle_cur_favorite(zvp_runtime_t *rt, uint32_t slot, const char *src)
{
    if (!rt || slot == 0u || slot >= rt->lut.num_slots) return;
    bool fav = false;
    int rc = zvp_lut_toggle_favorite(&rt->lut, slot, &fav);
    zvp_logf("[lut] fav toggle(%s) slot=%u -> fav=%d rc=%d",
             src ? src : "?", (unsigned)slot, fav ? 1 : 0, rc);
    if (s_drw.cat == ZVP_LUT_CAT_FAV) {
        rebuild_visible_rows(&rt->lut);
        if (!fav && s_drw.row_slots[0] == 0xFFu &&
            rt->ui.focused_obj && lv_obj_get_parent(rt->ui.focused_obj) == s_drw.list) {
            zvp_ui_set_focus_obj(&rt->ui, s_drw.btn_top[1]);
        }
    }
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
}

static void step_fine_param(zvp_runtime_t *rt, int delta, const char *src)
{
    if (!rt || rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) return;
    if ((uint32_t)s_drw.fine_param >= ZVP_DRW_FINE_COUNT) {
        s_drw.fine_param = ZVP_LUT_PARAM_STRENGTH;
    }
    int rc = zvp_lut_adjust_param_step(&rt->lut, s_drw.fine_param, delta);
    rt->lut_cfg_dirty_ms = zvp_monotonic_ms();
    rt->lut.cfg_dirty = true;
    zvp_logf("[lut] drawer fine step slot=%u p=%d d=%d rc=%d src=%s",
             (unsigned)rt->lut.active_sel, (int)s_drw.fine_param, delta, rc, src ? src : "?");
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
}

static void enter_sd_mode(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    uint32_t cnt = 0u;
    int rc = zvp_lut_scan_sd_bundles(&rt->lut, s_drw.sd_items, ZVP_LUT_SD_MAX_ITEMS, &cnt);
    s_drw.sd_count = (uint8_t)((cnt <= ZVP_LUT_SD_MAX_ITEMS) ? cnt : ZVP_LUT_SD_MAX_ITEMS);
    s_drw.sd_has_card_files = false;
    for (uint32_t i = 0u; i < s_drw.sd_count; i++) {
        if (!s_drw.sd_items[i].is_embedded) {
            s_drw.sd_has_card_files = true;
            break;
        }
    }
    s_drw.sd_mode = true;
    s_drw.ruler_open = false;
    zvp_logf("[lut] drawer SD mode src=%s rc=%d cnt=%u", src ? src : "?", rc, (unsigned)s_drw.sd_count);
    zvp_ui_sync_overlay(&rt->ui);
    if (sd_visible_rows() > 0u && s_drw.row_btns[0]) {
        zvp_ui_set_focus_obj(&rt->ui, s_drw.row_btns[0]);
    }
}

static void activate_sd_row(zvp_runtime_t *rt, uint32_t row_idx, const char *src)
{
    if (!rt) return;
    if (!s_drw.sd_has_card_files && row_idx == 0u) {
        enter_sd_mode(rt, "rescan");
        return;
    }
    uint32_t item_idx = s_drw.sd_has_card_files ? row_idx : (row_idx - 1u);
    if (item_idx >= s_drw.sd_count) return;
    const zvp_lut_sd_item_t *it = &s_drw.sd_items[item_idx];
    int rc = zvp_lut_hot_import_item(&rt->lut, it);
    zvp_logf("[lut] drawer hot import (%s) src=%s -> rc=%d", it->name, src ? src : "?", rc);
    if (rc == 0) {
        s_drw.sd_mode = false;
        for (uint32_t i = 1u; i <= ZVP_DRW_THUMBS; ++i) s_thumb[i].slot = 0u; /* slots changed */
        if (rt->lut.active_sel > 0u) {
            s_drw.cat = lut_slot_category(&rt->lut, rt->lut.active_sel);
            if (s_drw.cat >= 1u) s_drw.last_brand_cat = s_drw.cat;
        }
        zvp_ui_overlay_lut_drawer_on_open(&rt->ui, rt);
    }
    zvp_ui_sync_overlay(&rt->ui);
}

/* Card of the LUT in use, or "Original". */
static lv_obj_t *active_card(const zvp_runtime_t *rt)
{
    int row = find_row_for_slot(rt->lut.active_sel);
    return row >= 0 ? s_drw.row_btns[row] : s_drw.btn_off;
}

static int top_index(void)
{
    return s_drw.sd_mode ? ZVP_DRW_TOP_COUNT - 1 : s_drw.cat == ZVP_LUT_CAT_FAV ? 1 : 1 + s_drw.cat;
}

static void select_top(zvp_runtime_t *rt, int idx, const char *src)
{
    if (idx == ZVP_DRW_TOP_COUNT - 1) {
        enter_sd_mode(rt, src);
        return;
    }
    s_drw.sd_mode = false;
    s_drw.cat = (uint8_t)(idx - 1); /* 1 = favourites (0), 2.. = brands (1..) */
    if (s_drw.cat != ZVP_LUT_CAT_FAV) s_drw.last_brand_cat = s_drw.cat;
    rebuild_visible_rows(&rt->lut);
    zvp_ui_sync_overlay(&rt->ui);
}

static void on_backdrop_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt && rt->input.lut_drawer_open && !s_drw.peeking) {
        close_drawer(rt, "touch_backdrop");
    }
}

static void on_top_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    if (!rt) return;
    if (idx == 0) {
        close_drawer(rt, "touch_back");
        return;
    }
    s_drw.ruler_open = false;
    select_top(rt, idx, "touch_top");
    if (!s_drw.sd_mode) zvp_ui_set_focus_obj(&rt->ui, active_card(rt));
}

static void on_adj_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || s_drw.sd_mode || rt->lut.active_sel == 0u) return;
    s_drw.ruler_open = !s_drw.ruler_open;
    if ((uint32_t)s_drw.fine_param >= ZVP_DRW_FINE_COUNT) s_drw.fine_param = ZVP_LUT_PARAM_STRENGTH;
    if (!s_drw.ruler_open) {
        (void)zvp_lut_flush_pending_cfg(&rt->lut);
        rt->lut_cfg_dirty_ms = 0u;
    }
    zvp_ui_set_focus_obj(&rt->ui, s_drw.ruler_open ? s_drw.fine_btns[s_drw.fine_param] : active_card(rt));
    zvp_ui_sync_overlay(&rt->ui);
}

static void on_off_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    s_drw.sd_mode = false;
    s_drw.ruler_open = false;
    zvp_ui_set_focus_obj(&rt->ui, s_drw.btn_off);
    zvp_ui_lut_trigger_preview_slot(rt, 0u, true, "drawer_off");
}

static void on_row_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    uint32_t row_idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (s_drw.sd_mode) {
        if (row_idx < sd_visible_rows()) {
            zvp_ui_set_focus_obj(&rt->ui, s_drw.row_btns[row_idx]);
            activate_sd_row(rt, row_idx, "touch_sd");
        }
        return;
    }
    if (row_idx >= s_drw.visible_count) return;
    uint32_t sel = s_drw.row_slots[row_idx];
    if (sel == 0u || sel == 0xFFu || sel >= rt->lut.num_slots) return;
    zvp_ui_set_focus_obj(&rt->ui, s_drw.row_btns[row_idx]);
    zvp_ui_lut_trigger_preview_slot(rt, sel, true, "drawer_row");
}

static void on_fav_float_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || s_drw.sd_mode || rt->lut.active_sel == 0u) return;
    toggle_cur_favorite(rt, rt->lut.active_sel, "touch_fav_float");
}

static void on_fine_tile_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || s_drw.sd_mode || rt->lut.active_sel == 0u) return;
    uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= ZVP_DRW_FINE_COUNT) return;

    s_drw.fine_param = (zvp_lut_param_t)idx;
    zvp_ui_set_focus_obj(&rt->ui, s_drw.fine_btns[idx]);
    zvp_ui_sync_overlay(&rt->ui);
}

static void on_single_reset_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) return;
    int def_v = param_default_bound_val(&rt->lut, rt->lut.active_sel, s_drw.fine_param);
    (void)zvp_lut_set_param_value(&rt->lut, s_drw.fine_param, def_v);
    rt->lut_cfg_dirty_ms = zvp_monotonic_ms();
    rt->lut.cfg_dirty = true;
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
}

static void on_group_reset_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) return;
    if (!zvp_lut_slot_is_modified(&rt->lut, rt->lut.active_sel)) return;
    (void)zvp_lut_reset_current_adjust(&rt->lut, true);
    rt->lut_cfg_dirty_ms = 0u;
    if (s_drw.fine_btns[s_drw.fine_param]) {
        zvp_ui_set_focus_obj(&rt->ui, s_drw.fine_btns[s_drw.fine_param]);
    }
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
}

static void on_soft_seg_clicked(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) return;
    int lv = (int)(uintptr_t)lv_event_get_user_data(e);
    (void)zvp_lut_set_param_value(&rt->lut, ZVP_LUT_PARAM_SOFT, lv);
    rt->lut_cfg_dirty_ms = zvp_monotonic_ms();
    rt->lut.cfg_dirty = true;
    zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
}

static void apply_peeking_visibility(bool peeking)
{
    s_drw.peeking = peeking;
    set_obj_hidden(s_drw.top_bar, peeking);
    set_obj_hidden(s_drw.fine_dock, peeking);
    set_obj_hidden(s_drw.btn_fav_float, peeking);
    set_obj_hidden(s_drw.btn_adj, peeking);
}

enum {
    ZVP_DRW_RULER_PREVIEW_THROTTLE_MS = 80u,
};

static bool flush_drag_pending_preview(zvp_runtime_t *rt, uint64_t now_ms, bool force)
{
    if (!rt || !s_drw.drag_preview_pending) {
        return false;
    }
    if (!force && s_drw.drag_last_commit_ms != 0u && now_ms >= s_drw.drag_last_commit_ms &&
        (now_ms - s_drw.drag_last_commit_ms) < ZVP_DRW_RULER_PREVIEW_THROTTLE_MS) {
        return false;
    }
    bool committed = false;
    uint32_t sel = s_drw.drag_pending_sel;
    zvp_lut_param_t param = s_drw.drag_pending_param;
    int target = s_drw.drag_pending_val;
    s_drw.drag_preview_pending = false;

    if (sel > 0u && sel < rt->lut.num_slots && rt->lut.active_sel == sel) {
        int cur = 0, lo = 0, hi = 1, zero = 0;
        bool bipolar = false;
        if (zvp_lut_get_param_bounds(&rt->lut, param, &cur, &lo, &hi, &zero, &bipolar) == 0 &&
            (cur != target || force)) {
            (void)zvp_lut_set_param_value(&rt->lut, param, target);
            rt->lut_cfg_dirty_ms = now_ms;
            rt->lut.cfg_dirty = true;
            s_drw.drag_last_commit_ms = now_ms;
            committed = true;
        }
    }
    return committed;
}

static void on_ruler_track_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt || !s_drw.ruler_track || s_drw.sd_mode ||
        rt->lut.active_sel == 0u || rt->lut.active_sel >= rt->lut.num_slots) {
        return;
    }

    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    lv_area_t area = {0, 0, 0, 0};
    if (indev) {
        lv_indev_get_point(indev, &pt);
    }
    lv_obj_get_coords(s_drw.ruler_track, &area);
    int16_t local_x = (int16_t)(pt.x - area.x1);

    if (code == LV_EVENT_PRESSED) {
        int cur = 0, lo = 0, hi = 1, zero = 0;
        bool bipolar = false;
        if (zvp_lut_get_param_bounds(&rt->lut, s_drw.fine_param, &cur, &lo, &hi, &zero, &bipolar) != 0) {
            return;
        }
        int total_steps = hi - lo;
        s_drw.drag_active = true;
        s_drw.drag_moved = false;
        s_drw.drag_preview_pending = false;
        s_drw.drag_start_x = local_x;
        s_drw.drag_start_val = cur;
        s_drw.drag_px_per_step = (total_steps <= 12) ? 22 : 15;
        return;
    }

    if (code == LV_EVENT_PRESSING && s_drw.drag_active) {
        int dx = (int)local_x - (int)s_drw.drag_start_x;
        if (!s_drw.drag_moved && (dx >= ZVP_DRW_RULER_PEEK_DX || dx <= -ZVP_DRW_RULER_PEEK_DX)) {
            s_drw.drag_moved = true;
            if (!s_drw.peeking) {
                apply_peeking_visibility(true);
            }
        }
        if (s_drw.drag_moved) {
            uint64_t now_ms = zvp_monotonic_ms();
            int diff = (int)s_drw.drag_start_x - (int)local_x; /* 物理滚轮：左滑增、右滑减 */
            int half = s_drw.drag_px_per_step / 2;
            int delta_steps = (diff >= 0) ? ((diff + half) / s_drw.drag_px_per_step)
                                          : ((diff - half) / s_drw.drag_px_per_step);
            int cur = 0, lo = 0, hi = 1, zero = 0;
            bool bipolar = false;
            if (zvp_lut_get_param_bounds(&rt->lut, s_drw.fine_param, &cur, &lo, &hi, &zero, &bipolar) == 0) {
                int target = s_drw.drag_start_val + delta_steps;
                if (target < lo) target = lo;
                if (target > hi) target = hi;
                int shown_cur = (s_drw.drag_preview_pending &&
                                 s_drw.drag_pending_sel == rt->lut.active_sel &&
                                 s_drw.drag_pending_param == s_drw.fine_param)
                                    ? s_drw.drag_pending_val
                                    : cur;
                if (target != shown_cur) {
                    s_drw.drag_preview_pending = true;
                    s_drw.drag_pending_val = target;
                    s_drw.drag_pending_param = s_drw.fine_param;
                    s_drw.drag_pending_sel = rt->lut.active_sel;
                    (void)flush_drag_pending_preview(rt, now_ms, false);
                    update_ruler_visual(rt);
                } else if (s_drw.drag_preview_pending) {
                    (void)flush_drag_pending_preview(rt, now_ms, false);
                }
            }
        }
        return;
    }

    if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && s_drw.drag_active) {
        bool moved = s_drw.drag_moved;
        s_drw.drag_active = false;
        s_drw.drag_moved = false;
        if (s_drw.drag_preview_pending) {
            (void)flush_drag_pending_preview(rt, zvp_monotonic_ms(), true);
        }
        if (s_drw.peeking) {
            apply_peeking_visibility(false);
            zvp_ui_overlay_lut_drawer_refresh(&rt->ui, rt);
        } else if (!moved && code == LV_EVENT_RELEASED) {
            int step = (local_x < ZVP_DRW_RULER_CENTER_X) ? -1 : 1;
            step_fine_param(rt, step, (step < 0) ? "ruler_tap_dec" : "ruler_tap_inc");
        }
    }
}

void zvp_ui_overlay_lut_drawer_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    memset(&s_drw, 0, sizeof(s_drw));
    s_drw.cat = ZVP_LUT_CAT_SONY;
    s_drw.last_brand_cat = ZVP_LUT_CAT_SONY;
    for (uint32_t i = 0u; i <= ZVP_DRW_THUMBS; ++i) s_thumb[i].slot = 0u;

    /* 0. 空白取景关闭遮罩层 (放在最底层，点击空白关抽屉且防 AF 穿透) */
    s_drw.backdrop = lv_obj_create(scr);
    lv_obj_remove_style_all(s_drw.backdrop);
    lv_obj_set_pos(s_drw.backdrop, 0, 0);
    lv_obj_set_size(s_drw.backdrop, ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT);
    lv_obj_set_style_bg_opa(s_drw.backdrop, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_drw.backdrop, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_drw.backdrop, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_drw.backdrop, on_backdrop_clicked, LV_EVENT_CLICKED, NULL);

    /* 1. Category bar */
    s_drw.top_bar = drw_box(scr, 0, 0, ZVP_SCREEN_WIDTH, 52, ZVP_COLOR_BG_BLACK, DRW_OPA);
    lv_obj_set_flex_flow(s_drw.top_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_drw.top_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(s_drw.top_bar, 4, 0);
    static const char *const k_top[ZVP_DRW_TOP_COUNT] = {
        ICO_BACK, ICO_STAR,
        ZVP_TR("索尼", "Sony", "Sony", "Sony", "Sony", "Sony", "索尼"),
        ZVP_TR("富士", "Fuji", "Fuji", "Fuji", "Fuji", "Fuji", "富士"),
        ZVP_TR("理光", "Ricoh", "Ricoh", "Ricoh", "Ricoh", "Ricoh", "理光"),
        ZVP_TR("松下", "Lumix", "Lumix", "Lumix", "Lumix", "Lumix", "松下"),
        ZVP_ES("Leica", ZVP_TR("哈徕", "Hs/Lc", "Hs/Lc", "Hs/Lc", "Hs/Lc", "Hs/Lc", "哈徠")),
        ZVP_TR("电影", "Cine", "Phim", "シネ", "หนัง", "Cine", "電影"),
        ZVP_ES("Otros", ZVP_TR("其他", "Other", "Khác", "他", "อื่น", "Lain", "其他")),
        "SD",
    };
    for (int i = 0; i < ZVP_DRW_TOP_COUNT; i++) {
        lv_obj_t *b = drw_btn(s_drw.top_bar, 46, 44, DRW_GREY, 0, on_top_clicked, (void *)(uintptr_t)i);
        if (i > 1 && i < ZVP_DRW_TOP_COUNT - 1) lv_obj_set_flex_grow(b, 1);
        lv_obj_center(zvp_ui_make_label(b, k_top[i], i < 2 ? &zvp_font_home_icons : &zvp_font_zh18,
                                        ZVP_COLOR_WHITE));
        s_drw.btn_top[i] = b;
    }

    /* 2. Cards */
    s_drw.left_panel = drw_box(scr, 0, ZVP_DRW_BOTTOM_Y, ZVP_SCREEN_WIDTH, 110, ZVP_COLOR_BG_BLACK, DRW_OPA);
    s_drw.list = drw_box(s_drw.left_panel, ZVP_DRW_CARD_W + 4, 0,
                         ZVP_SCREEN_WIDTH - ZVP_DRW_CARD_W - 4, 110, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_flex_flow(s_drw.list, LV_FLEX_FLOW_ROW);
    lv_obj_add_flag(s_drw.list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_drw.list, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_set_scroll_dir(s_drw.list, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(s_drw.list, LV_SCROLLBAR_MODE_OFF);

    thumb_fill(0u, NULL);
    for (uint32_t i = 0u; i <= ZVP_LUT_NUM_SLOTS; i++) {
        bool original = i == ZVP_LUT_NUM_SLOTS;
        lv_obj_t *card = drw_btn(original ? s_drw.left_panel : s_drw.list, ZVP_DRW_CARD_W, 110,
                                 DRW_GREY, 0, original ? on_off_clicked : on_row_clicked,
                                 (void *)(uintptr_t)i);
        lv_obj_set_style_radius(card, 0, 0);
        lv_obj_set_style_bg_opa(card, 0, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(card, 0, LV_STATE_FOCUSED); /* the picture frame shows focus */
        lv_obj_set_style_outline_width(card, 0, LV_STATE_FOCUSED);

        /* Grey tile until the picture is computed; its outline is the selection frame. */
        lv_obj_t *img = lv_image_create(card);
        lv_obj_set_pos(img, 7, 9);
        lv_obj_set_size(img, ZVP_THUMB_W, ZVP_THUMB_H);
        lv_obj_set_style_radius(img, 12, 0);
        lv_obj_set_style_bg_color(img, DRW_GREY, 0);
        lv_obj_set_style_outline_color(img, DRW_YELLOW, 0);
        lv_obj_set_style_outline_pad(img, 1, 0);

        lv_obj_t *name = zvp_ui_make_label(card, original ? "Original" : "LUT",
                                           DRW_FONT_SMALL, ZVP_COLOR_WHITE);
        lv_obj_set_pos(name, 3, 82);
        lv_obj_set_size(name, ZVP_DRW_CARD_W - 6, lv_font_get_line_height(DRW_FONT_SMALL));
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
        if (original) {
            lv_image_set_src(img, &s_thumb[0].dsc);
            s_drw.btn_off = card;
            s_drw.lbl_off_txt = name;
            break;
        }
        lv_obj_t *fav = zvp_ui_make_label(card, "\xee\x80\x8a", &zvp_font_lut_icons, DRW_YELLOW);
        lv_obj_set_pos(fav, 78, 12);
        lv_obj_add_flag(fav, LV_OBJ_FLAG_HIDDEN);
        lv_obj_t *badge = zvp_ui_make_label(card, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(badge, 7, 30);
        lv_obj_set_width(badge, ZVP_THUMB_W);
        lv_obj_set_style_text_align(badge, LV_TEXT_ALIGN_CENTER, 0);
        s_drw.row_btns[i] = card;
        s_drw.row_imgs[i] = img;
        s_drw.row_names[i] = name;
        s_drw.row_favs[i] = fav;
        s_drw.row_badges[i] = badge;
    }

    /* 3. Name + favourite, and Adjust */
    s_drw.btn_fav_float = drw_btn(scr, LV_SIZE_CONTENT, 40, ZVP_COLOR_BG_BLACK, DRW_OPA, on_fav_float_clicked, NULL);
    lv_obj_set_style_radius(s_drw.btn_fav_float, 20, 0);
    lv_obj_set_pos(s_drw.btn_fav_float, 16, 270);
    lv_obj_set_style_pad_hor(s_drw.btn_fav_float, 16, 0);
    lv_obj_set_style_pad_column(s_drw.btn_fav_float, 8, 0);
    lv_obj_set_flex_flow(s_drw.btn_fav_float, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_drw.btn_fav_float, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_drw.lbl_fav_txt = zvp_ui_make_label(s_drw.btn_fav_float, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
    s_drw.lbl_fav_ico = zvp_ui_make_label(s_drw.btn_fav_float, ICO_STAR, &zvp_font_home_icons, ZVP_COLOR_WHITE);

    s_drw.btn_adj = drw_btn(scr, LV_SIZE_CONTENT, 40, ZVP_COLOR_BG_BLACK, DRW_OPA, on_adj_clicked, NULL);
    lv_obj_set_style_radius(s_drw.btn_adj, 20, 0);
    lv_obj_align(s_drw.btn_adj, LV_ALIGN_TOP_RIGHT, -16, 270);
    lv_obj_set_style_pad_hor(s_drw.btn_adj, 18, 0);
    s_drw.lbl_adj = zvp_ui_make_label(s_drw.btn_adj, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(s_drw.lbl_adj);

    /* 4. Ruler: name and value (tap = default) | track | reset all */
    s_drw.ruler_bar = drw_box(scr, 0, ZVP_DRW_BOTTOM_Y, ZVP_SCREEN_WIDTH, 42, ZVP_COLOR_BG_BLACK, DRW_OPA);
    s_drw.btn_single_rst = drw_btn(s_drw.ruler_bar, 118, 42, DRW_GREY, 0, on_single_reset_clicked, NULL);
    s_drw.lbl_ruler_name = zvp_ui_make_label(s_drw.btn_single_rst, "", DRW_FONT_SMALL, ZVP_COLOR_WHITE);
    lv_obj_align(s_drw.lbl_ruler_name, LV_ALIGN_LEFT_MID, 12, 0);
    s_drw.lbl_ruler_val = zvp_ui_make_label(s_drw.btn_single_rst, "", DRW_FONT_SMALL, DRW_YELLOW);
    lv_obj_align(s_drw.lbl_ruler_val, LV_ALIGN_RIGHT_MID, -2, 0);

    s_drw.ruler_track = drw_box(s_drw.ruler_bar, 120, 1, ZVP_DRW_RULER_W, 41, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_add_flag(s_drw.ruler_track, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(s_drw.ruler_track, on_ruler_track_event, LV_EVENT_ALL, NULL);
    for (uint32_t i = 0u; i < ZVP_DRW_RULER_MAX_TICKS; i++) {
        s_drw.ruler_ticks[i] = drw_box(s_drw.ruler_track, 0, 0, 1, 9, ZVP_COLOR_TEXT_SUB_B1, 136);
        lv_obj_add_flag(s_drw.ruler_ticks[i], LV_OBJ_FLAG_HIDDEN);
    }
    s_drw.ruler_def_dot = drw_box(s_drw.ruler_track, 0, 33, 4, 4, ZVP_COLOR_WHITE, LV_OPA_COVER);
    s_drw.ruler_ptr = drw_box(s_drw.ruler_track, ZVP_DRW_RULER_CENTER_X - 1, 5, 3, 30, DRW_YELLOW, LV_OPA_COVER);

    /* Diffusion has three fixed steps instead of a ruler */
    s_drw.soft_box = drw_box(s_drw.ruler_bar, 120, 1, ZVP_DRW_RULER_W, 41, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_flex_flow(s_drw.soft_box, LV_FLEX_FLOW_ROW);
    static const char *const k_soft_labels[3] = {
        ZVP_ES("No", ZVP_TR("原生", "Orig", "Gốc", "標準", "เดิม", "Asli", "原生")),
        ZVP_ES("Suave", ZVP_TR("柔边", "Soft", "Mềm", "ソフト", "นุ่ม", "Lembut", "柔邊")),
        ZVP_ES("Niebla", ZVP_TR("黑柔", "Mist", "Sương", "ミスト", "มิสต์", "Kabut", "黑柔")),
    };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *sb = drw_btn(s_drw.soft_box, 100, 40, DRW_GREY, 0, on_soft_seg_clicked, (void *)(uintptr_t)i);
        lv_obj_set_flex_grow(sb, 1);
        lv_obj_center(zvp_ui_make_label(sb, k_soft_labels[i], &zvp_font_zh18, ZVP_COLOR_WHITE));
        s_drw.soft_btns[i] = sb;
    }
    lv_obj_add_flag(s_drw.soft_box, LV_OBJ_FLAG_HIDDEN);

    s_drw.btn_group_rst = drw_btn(s_drw.ruler_bar, 108, 42, DRW_GREY, 0, on_group_reset_clicked, NULL);
    lv_obj_set_pos(s_drw.btn_group_rst, 526, 0);
    s_drw.lbl_group_rst_txt = zvp_ui_make_label(s_drw.btn_group_rst,
        ZVP_ES("Restaurar", ZVP_TR("重置", "Reset", "Đặt", "リセット", "รีเซ็ต", "Reset", "重置")),
        DRW_FONT_SMALL, ZVP_COLOR_TEXT_DIS);
    lv_obj_center(s_drw.lbl_group_rst_txt);

    /* 5. The 9 parameters */
    s_drw.fine_dock = drw_box(scr, 0, ZVP_DRW_BOTTOM_Y + 42, ZVP_SCREEN_WIDTH, 68, ZVP_COLOR_BG_BLACK, DRW_OPA);
    for (uint32_t i = 0u; i < ZVP_DRW_FINE_COUNT; i++) {
        lv_obj_t *tile = drw_btn(s_drw.fine_dock, 70, 68, DRW_GREY, 0, on_fine_tile_clicked, (void *)(uintptr_t)i);
        lv_obj_set_style_radius(tile, 12, 0);
        lv_obj_set_pos(tile, 5 + 70 * (int32_t)i, 0);
        lv_obj_set_style_border_width(tile, 0, LV_STATE_FOCUSED); /* the yellow pill shows focus */
        lv_obj_set_style_outline_width(tile, 0, LV_STATE_FOCUSED);
        lv_obj_t *pill = drw_box(tile, 6, 2, 58, 40, DRW_GREY, LV_OPA_COVER);
        lv_obj_set_style_radius(pill, 20, 0);
        s_drw.fine_vals[i] = zvp_ui_make_label(pill, "0", &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_center(s_drw.fine_vals[i]);
        lv_obj_align(zvp_ui_make_label(tile, k_param_names[i], DRW_FONT_SMALL, ZVP_COLOR_WHITE),
                     LV_ALIGN_TOP_MID, 0, 45);
        s_drw.fine_pills[i] = pill;
        s_drw.fine_btns[i] = tile;
    }

    zvp_ui_overlay_lut_drawer_sync(ui, zvp_runtime_get(), false);
}

void zvp_ui_overlay_lut_drawer_on_open(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    if (!ui || !rt) return;
    s_drw.sd_mode = false;
    s_drw.ruler_open = false;
    s_drw.peeking = false;
    if (rt->lut.active_sel > 0u && rt->lut.active_sel < rt->lut.num_slots) {
        if (!(s_drw.cat == ZVP_LUT_CAT_FAV && zvp_lut_is_favorite(&rt->lut, rt->lut.active_sel))) {
            s_drw.cat = lut_slot_category(&rt->lut, rt->lut.active_sel);
            s_drw.last_brand_cat = s_drw.cat;
        }
        rebuild_visible_rows(&rt->lut);
        zvp_ui_overlay_lut_drawer_refresh(ui, rt);
        int row = find_row_for_slot(rt->lut.active_sel);
        if (row >= 0 && s_drw.row_btns[row]) {
            zvp_ui_set_focus_obj(ui, s_drw.row_btns[row]);
            return;
        }
    } else if (s_drw.cat == ZVP_LUT_CAT_FAV && zvp_lut_favorite_count(&rt->lut) == 0u) {
        s_drw.cat = ZVP_LUT_CAT_SONY;
        s_drw.last_brand_cat = ZVP_LUT_CAT_SONY;
    }
    rebuild_visible_rows(&rt->lut);
    zvp_ui_overlay_lut_drawer_refresh(ui, rt);
    if (s_drw.btn_off) {
        zvp_ui_set_focus_obj(ui, s_drw.btn_off);
    }
}

static void set_card_selected(lv_obj_t *card, bool has_picture, bool selected)
{
    lv_obj_t *img = lv_obj_get_child(card, 0);
    int32_t w = selected ? 3 : 0;
    if (lv_obj_get_style_outline_width(img, 0) != w) lv_obj_set_style_outline_width(img, w, 0);
    zvp_ui_set_bg_opa_if_changed(img, has_picture ? LV_OPA_TRANSP : LV_OPA_COVER);
    zvp_ui_set_text_color_if_changed(lv_obj_get_child(card, 1), selected ? DRW_YELLOW : ZVP_COLOR_WHITE);
}

void zvp_ui_overlay_lut_drawer_refresh(zvp_ui_t *ui, zvp_runtime_t *rt)
{
    if (!ui || !rt || !s_drw.top_bar) return;

    uint32_t nslots = (rt->lut.num_slots > 0u && rt->lut.num_slots <= ZVP_LUT_NUM_SLOTS)
                          ? rt->lut.num_slots
                          : 1u;
    uint32_t cur_sel = (rt->lut.active_sel < nslots) ? rt->lut.active_sel : 0u;
    char buf[ZVP_LUT_NAME_BYTES + 8u];

    /* 1. Categories */
    for (int i = 1; i < ZVP_DRW_TOP_COUNT; i++) {
        set_pill_selected(s_drw.btn_top[i], i == top_index());
    }

    /* 2. Cards */
    if (!s_drw.sd_mode) rebuild_visible_rows(&rt->lut);
    uint32_t vis = s_drw.sd_mode ? sd_visible_rows() : s_drw.visible_count;
    for (uint32_t r = 0u; r < ZVP_LUT_NUM_SLOTS; r++) {
        lv_obj_t *row = s_drw.row_btns[r];
        set_obj_hidden(row, r >= vis);
        if (r >= vis) continue;
        const char *badge = "";
        char badge_buf[16];
        bool selected = false, fav = false, thumb = false;
        if (s_drw.sd_mode) {
            if (!s_drw.sd_has_card_files && r == 0u) {
                snprintf(buf, sizeof(buf), "%s", ZVP_ES("Sin packs", ZVP_TR("无SD包", "No SD", "Thiếu thẻ", "SDなし", "ไม่มี SD", "No SD", "無SD包")));
                badge = ZVP_ES("Buscar", ZVP_TR("重扫", "Scan", "Quét", "再スキャン", "สแกน", "Pindai", "重掃"));
            } else {
                const zvp_lut_sd_item_t *it = &s_drw.sd_items[s_drw.sd_has_card_files ? r : (r - 1u)];
                snprintf(buf, sizeof(buf), "%s", it->name);
                size_t nlen = strlen(buf);
                if (!it->is_embedded && nlen > 7u &&
                    (strcmp(buf + nlen - 7u, ".zplook") == 0 || strcmp(buf + nlen - 7u, ".ZPLOOK") == 0)) {
                    buf[nlen - 7u] = '\0';
                }
                snprintf(badge_buf, sizeof(badge_buf), "%u", (unsigned)it->look_count);
                badge = badge_buf;
                selected = it->is_current;
            }
            selected = selected || ui->focused_obj == row;
        } else if (s_drw.row_slots[r] == 0xFFu) {
            snprintf(buf, sizeof(buf), "%s", ZVP_ES("Sin favoritos", ZVP_TR("暂无收藏", "No Favs", "Trống", "登録なし", "ว่าง", "Kosong", "暫無收藏")));
        } else {
            uint32_t slot = s_drw.row_slots[r];
            snprintf(buf, sizeof(buf), "%s", slot < nslots ? rt->lut.look_names[slot] : "LUT");
            selected = slot == cur_sel;
            fav = zvp_lut_is_favorite(&rt->lut, slot);
            thumb = r < ZVP_DRW_THUMBS && s_thumb[r + 1u].slot == slot;
        }
        for (char *p = buf; *p; ++p) {
            if (*p == '_') *p = ' ';
        }
        /* LONG_DOT rewrites the label text, so compare against our own copy */
        static char s_names[ZVP_LUT_NUM_SLOTS][24];
        if (strncmp(s_names[r], buf, sizeof(s_names[r]) - 1u) != 0) {
            snprintf(s_names[r], sizeof(s_names[r]), "%.23s", buf);
            lv_label_set_text(s_drw.row_names[r], buf);
        }
        zvp_ui_set_label_if_changed(s_drw.row_badges[r], badge);
        set_obj_hidden(s_drw.row_favs[r], !fav);
        const void *src = thumb ? &s_thumb[r + 1u].dsc : NULL;
        if (lv_image_get_src(s_drw.row_imgs[r]) != src) lv_image_set_src(s_drw.row_imgs[r], src);
        set_card_selected(row, src != NULL, selected);
    }
    set_card_selected(s_drw.btn_off, true, !s_drw.sd_mode && cur_sel == 0u);

    /* Another category: back to the start, then to the card in use */
    static uint8_t s_prev_top = 0xFFu;
    if (s_prev_top != (uint8_t)top_index()) {
        s_prev_top = (uint8_t)top_index();
        lv_obj_update_layout(s_drw.list);
        lv_obj_scroll_to_x(s_drw.list, 0, LV_ANIM_OFF);
        int row = s_drw.sd_mode ? -1 : find_row_for_slot(cur_sel);
        if (row >= 0) lv_obj_scroll_to_view(s_drw.row_btns[row], LV_ANIM_OFF);
    }

    /* 3. Pills and the adjust panel */
    bool can_adjust = !s_drw.sd_mode && cur_sel > 0u;
    bool adjust = can_adjust && s_drw.ruler_open;
    set_obj_hidden(s_drw.top_bar, s_drw.peeking);
    set_obj_hidden(s_drw.left_panel, adjust);
    set_obj_hidden(s_drw.btn_fav_float, s_drw.peeking || s_drw.sd_mode);
    set_obj_hidden(s_drw.btn_adj, s_drw.peeking || !can_adjust);
    set_obj_hidden(s_drw.fine_dock, s_drw.peeking || !adjust);
    set_obj_hidden(s_drw.ruler_bar, !adjust);

    snprintf(buf, sizeof(buf), "%s", cur_sel > 0u ? rt->lut.look_names[cur_sel] : ZVP_ES("Sin LUT", "No LUT"));
    for (char *p = buf; *p; ++p) {
        if (*p == '_') *p = ' ';
    }
    zvp_ui_set_label_if_changed(s_drw.lbl_fav_txt, buf);
    bool is_fav = cur_sel > 0u && zvp_lut_is_favorite(&rt->lut, cur_sel);
    set_obj_hidden(s_drw.lbl_fav_ico, cur_sel == 0u);
    zvp_ui_set_label_if_changed(s_drw.lbl_fav_ico, is_fav ? ICO_STARRED : ICO_STAR);
    zvp_ui_set_text_color_if_changed(s_drw.lbl_fav_ico, is_fav ? DRW_YELLOW : ZVP_COLOR_WHITE);
    zvp_ui_set_label_if_changed(s_drw.lbl_adj, adjust ? ZVP_ES("Listo", "Done") : ZVP_ES("Ajustar", "Adjust"));
    zvp_ui_set_text_color_if_changed(s_drw.lbl_adj, adjust ? DRW_YELLOW : ZVP_COLOR_WHITE);
    if (!adjust) return;

    for (uint32_t i = 0u; i < ZVP_DRW_FINE_COUNT; i++) {
        zvp_lut_param_t p = (zvp_lut_param_t)i;
        format_param_dock_text(&rt->lut, cur_sel, p, buf, sizeof(buf));
        zvp_ui_set_label_if_changed(s_drw.fine_vals[i], buf);
        int cur_v = 0, lo = 0, hi = 0, zero = 0;
        bool bp = false;
        bool mod = zvp_lut_get_param_bounds(&rt->lut, p, &cur_v, &lo, &hi, &zero, &bp) == 0 &&
                   cur_v != param_default_bound_val(&rt->lut, cur_sel, p);
        bool sel = s_drw.fine_param == p;
        zvp_ui_set_bg_color_if_changed(s_drw.fine_pills[i], sel ? DRW_YELLOW : DRW_GREY);
        zvp_ui_set_text_color_if_changed(s_drw.fine_vals[i], sel   ? ZVP_COLOR_BG_BLACK
                                                             : mod ? DRW_YELLOW
                                                                   : ZVP_COLOR_WHITE);
    }
    update_ruler_visual(rt);
}

void zvp_ui_overlay_lut_drawer_sync(zvp_ui_t *ui, zvp_runtime_t *rt, bool open)
{
    if (!ui || !rt || !s_drw.top_bar) return;

    if (!open) {
        if (s_drw.drag_preview_pending) {
            (void)flush_drag_pending_preview(rt, zvp_monotonic_ms(), true);
        }
            s_drw.ruler_open = false;
        s_drw.peeking = false;
        s_drw.drag_active = false;
        s_drw.drag_preview_pending = false;
        zvp_input_set_lut_ruler_active(&rt->input, false);
        set_obj_hidden(s_drw.backdrop, true);
        set_obj_hidden(s_drw.top_bar, true);
        set_obj_hidden(s_drw.left_panel, true);
        set_obj_hidden(s_drw.btn_fav_float, true);
        set_obj_hidden(s_drw.btn_adj, true);
        set_obj_hidden(s_drw.fine_dock, true);
        set_obj_hidden(s_drw.ruler_bar, true);
        return;
    }

    bool show_fine = (!s_drw.sd_mode && rt->lut.active_sel > 0u && rt->lut.active_sel < rt->lut.num_slots);
    zvp_input_set_lut_ruler_active(&rt->input, show_fine && s_drw.ruler_open);

    set_obj_hidden(s_drw.backdrop, false);
    zvp_ui_overlay_lut_drawer_refresh(ui, rt);
}

/* Focus a card; moving with the keys previews its LUT at once. */
static void focus_card(zvp_ui_t *ui, zvp_runtime_t *rt, int row, const char *src)
{
    zvp_ui_set_focus_obj(ui, row < 0 ? s_drw.btn_off : s_drw.row_btns[row]);
    uint32_t slot = row < 0 ? 0u : s_drw.row_slots[row];
    if (s_drw.sd_mode || slot == 0xFFu || slot >= rt->lut.num_slots) {
        zvp_ui_sync_overlay(ui);
    } else if (slot != rt->lut.active_sel) {
        zvp_ui_lut_trigger_preview_slot(rt, slot, false, src);
    }
}

/* Keys: left/right (or the wheel) walk the row in focus, up goes to the categories, down to the
 * adjustments. On an adjustment up/down (or the wheel) change its value and OK goes back. */
bool zvp_ui_overlay_lut_drawer_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    if (!ui || !rt || !rt->input.lut_drawer_open) {
        return false;
    }
    lv_obj_t *cur = ui->focused_obj;
    rebuild_visible_rows(&rt->lut);
    int vis = (int)(s_drw.sd_mode ? sd_visible_rows() : s_drw.visible_count);
    int step = (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT))  ? 1
               : (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) ? -1
                                                                     : 0;
    bool wheel = (act_mask & (ZVP_ACT_DIAL_NEXT | ZVP_ACT_DIAL_PREV)) != 0u;

    /* 1. Categories */
    for (int i = 0; i < ZVP_DRW_TOP_COUNT; i++) {
        if (cur != s_drw.btn_top[i]) continue;
        if (step != 0) {
            int next = i + step;
            if (wheel) next = (next + ZVP_DRW_TOP_COUNT) % ZVP_DRW_TOP_COUNT;
            if (next < 0) {
                close_drawer(rt, "key_top_left");
            } else if (next < ZVP_DRW_TOP_COUNT) {
                if (next > 0) select_top(rt, next, "key_top");
                zvp_ui_set_focus_obj(ui, s_drw.btn_top[next]);
                zvp_ui_overlay_lut_drawer_refresh(ui, rt);
            }
        } else if (i == 0 && (act_mask & ZVP_ACT_NAV_ENTER)) {
            close_drawer(rt, "key_back");
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_NAV_ENTER)) {
            if (s_drw.sd_mode) {
                focus_card(ui, rt, vis > 0 ? 0 : -1, "drawer_top_down");
            } else {
                zvp_ui_set_focus_obj(ui, active_card(rt));
            }
            zvp_ui_overlay_lut_drawer_refresh(ui, rt);
        }
        return true;
    }

    /* 2. Cards; row -1 is "Original" */
    for (int r = -1; r < vis; r++) {
        if (cur != (r < 0 ? s_drw.btn_off : s_drw.row_btns[r])) continue;
        if (step != 0) {
            int next = r + step;
            if (wheel) next = next >= vis ? -1 : next < -1 ? vis - 1 : next;
            if (next < -1) {
                close_drawer(rt, "key_card_left");
            } else if (next < vis) {
                focus_card(ui, rt, next, "drawer_key");
            }
        } else if (act_mask & ZVP_ACT_NAV_UP) {
            zvp_ui_set_focus_obj(ui, s_drw.btn_top[top_index()]);
            zvp_ui_overlay_lut_drawer_refresh(ui, rt);
        } else if (act_mask & ZVP_ACT_NAV_DOWN) {
            on_adj_clicked(NULL);
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            if (r < 0) {
                on_off_clicked(NULL);
            } else if (s_drw.sd_mode) {
                activate_sd_row(rt, (uint32_t)r, "key_sd_row");
                return true;
            } else if (s_drw.row_slots[r] == 0xFFu) {
                return true;
            } else {
                zvp_ui_lut_trigger_preview_slot(rt, s_drw.row_slots[r], true, "drawer_ok_sel");
            }
            close_drawer(rt, "drawer_ok");
        }
        return true;
    }

    /* 3. Adjustments */
    if (s_drw.ruler_open && cur == s_drw.btn_group_rst) {
        if (act_mask & ZVP_ACT_NAV_ENTER) {
            on_group_reset_clicked(NULL);
        } else if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_NAV_DOWN)) {
            zvp_ui_set_focus_obj(ui, s_drw.fine_btns[s_drw.fine_param]);
        }
        return true;
    }
    for (int i = 0; s_drw.ruler_open && i < ZVP_DRW_FINE_COUNT; i++) {
        if (cur != s_drw.fine_btns[i]) continue;
        if (act_mask & (ZVP_ACT_NAV_UP | ZVP_ACT_DIAL_NEXT)) {
            step_fine_param(rt, 1, "key_fine_inc");
        } else if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_PREV)) {
            step_fine_param(rt, -1, "key_fine_dec");
        } else if (act_mask & ZVP_ACT_NAV_ENTER) {
            on_adj_clicked(NULL);
        } else if (step != 0) {
            int next = i + step;
            if (next >= ZVP_DRW_FINE_COUNT) {
                if (zvp_lut_slot_is_modified(&rt->lut, rt->lut.active_sel)) {
                    zvp_ui_set_focus_obj(ui, s_drw.btn_group_rst);
                }
            } else if (next >= 0) {
                s_drw.fine_param = (zvp_lut_param_t)next;
                zvp_ui_set_focus_obj(ui, s_drw.fine_btns[next]);
                zvp_ui_overlay_lut_drawer_refresh(ui, rt);
            }
        }
        return true;
    }

    zvp_ui_overlay_lut_drawer_on_open(ui, rt);
    return true;
}

void zvp_ui_overlay_lut_drawer_tick(zvp_runtime_t *rt, uint64_t now_ms)
{
    if (!rt || !rt->input.lut_drawer_open || !s_drw.top_bar) {
        return;
    }
    if (!s_drw.drag_preview_pending) {
        thumbs_step(&rt->lut);
        return;
    }
    (void)flush_drag_pending_preview(rt, now_ms, false);
}

void zvp_ui_overlay_lut_drawer_reset_state(void)
{
    s_drw.sd_mode = false;
    s_drw.ruler_open = false;
    s_drw.peeking = false;
    s_drw.drag_active = false;
    s_drw.drag_preview_pending = false;
    s_drw.drag_last_commit_ms = 0u;
    s_drw.ruler_cache_valid = false;
    s_drw.cat = ZVP_LUT_CAT_SONY;
    s_drw.last_brand_cat = ZVP_LUT_CAT_SONY;
    s_drw.fine_param = ZVP_LUT_PARAM_STRENGTH;
}
