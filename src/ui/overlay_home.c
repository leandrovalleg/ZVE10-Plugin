#include "zvp_ui_internal.h"

/* ============================================================================
 * Home screen: the simple controls shown over the live view while the camera is
 * in standby. Everything here calls an existing plugin module or stock setter;
 * this file only draws and dispatches. y=428..479 is Sony's bottom bar and stays free.
 * ========================================================================== */
#if ZVP_FEAT_HOME

#define HOME_YELLOW     lv_color_hex(0xFFDD00)
#define HOME_GREY       lv_color_hex(0x333333)
#define HOME_OPA        0x88
#define HOME_STRIP_Y    346
#define HOME_STRIP_H    82
#define HOME_OPTS_Y     286
#define HOME_OPTS_H     52
#define HOME_CHIP_Y     12
#define HOME_CHIP_H     40
#define HOME_POLL_MS    100u
#define HOME_VALUES_MS  500u

#define ICO_LUT    "\xEE\x84\x80"
#define ICO_LOCK   "\xEE\x84\x81"
#define ICO_FRAME  "\xEE\x84\x82"
#define ICO_MORE   "\xEE\x84\x83"
#define ICO_CLOSE  "\xEE\x84\x85"
#define ICO_HIDE   "\xEE\x84\x88"
#define ICO_SHOW   "\xEE\x84\x89"

enum { B_LUT, B_MODE, B_PP, B_FOCUS, B_LOCK, B_FRAME, B_MORE, B_COUNT, B_NONE = B_COUNT };
enum { T_FALSE, T_GATE, T_THIRDS, T_TEMP, T_DEXP, T_MENU, T_COUNT };
#define HOME_MAX_OPTS (ZVP_ASPECT_PRESET_COUNT + 1u)

static struct {
    lv_obj_t *strip, *circle[B_COUNT], *ico[B_COUNT];
    lv_obj_t *opts, *opt[HOME_MAX_OPTS];
    lv_obj_t *panel, *tile[T_COUNT], *tile_val[T_COUNT];
    lv_obj_t *chip_lut, *lbl_lut, *chip_tog, *lbl_tog, *lbl_temp;
} s_w;

typedef struct {
    bool    standby;
    int32_t mode;  /* 1..4 = P/A/S/M, anything else = automatic or unknown */
    int     pp;    /* 0 = off, 1..10, -1 unknown */
    int     focus; /* ZVP_FB_FOCUS_MODE_*, -1 unknown */
} home_cam_t;

static home_cam_t s_cam = {.pp = -1, .focus = -1};
static uint64_t s_poll_ms, s_values_ms, s_scroll_ms;
static uint8_t s_open = B_NONE;
static uint8_t s_opts_for = B_NONE; /* which option list the pill currently holds */
/* ponytail: resets to shown on every boot; add a prefs field if people want it kept */
static bool s_collapsed;
static bool s_shown;
static bool s_gate_failed;

static void home_update(void)
{
    zvp_ui_sync_overlay(&zvp_runtime_get()->ui);
}

/* ---- options pill ------------------------------------------------------- */

static uint32_t opts_count(uint8_t which)
{
    switch (which) {
    case B_MODE:  return 4u;
    case B_PP:    return 11u;
    case B_FOCUS: return 2u;
    case B_LOCK:  return ZVP_REC_LOCK_MODE_COUNT;
    case B_FRAME: return HOME_MAX_OPTS;
    default:      return 0u;
    }
}

static const char *opt_label(uint8_t which, uint32_t i, char *buf, size_t cap)
{
    static const char *const k_mode[] = {"P", "A", "S", "M"};
    static const char *const k_lock[] = {"No", "AWB", "AE", "AWB+AE"};
    switch (which) {
    case B_MODE:  return k_mode[i];
    case B_FOCUS: return i == 0u ? "AF" : "MF";
    case B_LOCK:  return k_lock[i];
    case B_FRAME: return i == 0u ? "No" : zvp_aspect_get_presets(NULL)[i - 1u].label;
    default:
        if (i == 0u) return "OFF";
        snprintf(buf, cap, "PP%u", (unsigned)i);
        return buf;
    }
}

static int opt_current(uint8_t which, const zvp_runtime_t *rt)
{
    switch (which) {
    case B_MODE:  return s_cam.mode >= 1 && s_cam.mode <= 4 ? (int)s_cam.mode - 1 : -1;
    case B_PP:    return s_cam.pp;
    case B_FOCUS: return s_cam.focus < 0 ? -1 : s_cam.focus == ZVP_FB_FOCUS_MODE_MF ? 1 : 0;
    case B_LOCK:  return (int)rt->rec_lock.mode;
    case B_FRAME: return rt->aspect.enabled ? (int)rt->aspect.preset_idx + 1 : 0;
    default:      return -1;
    }
}

static void frame_apply(zvp_runtime_t *rt, bool enable, uint8_t preset)
{
    if (enable) {
        zvp_aspect_select_preset(&rt->aspect, preset);
    }
    zvp_aspect_set_enabled(&rt->aspect, enable);
    zvp_aspect_recompute(&rt->aspect, zvp_input_is_ui_rotated_180(&rt->input));
    zvp_runtime_save_prefs();
    zvp_ui_refresh(&rt->ui);
}

static void on_opt(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    uint32_t i = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    uint64_t now = zvp_monotonic_ms();
    switch (s_opts_for) {
    case B_MODE:
        if (zvp_runtime_set_exposure_mode((int32_t)i + 1)) s_cam.mode = (int32_t)i + 1;
        break;
    case B_PP:
        if (zvp_bridge_picture_profile_apply((int)i)) s_cam.pp = (int)i;
        break;
    case B_FOCUS: {
        int mode = i == 0u ? ZVP_FB_FOCUS_MODE_AF : ZVP_FB_FOCUS_MODE_MF;
        if (rt->fb.ops.set_focus_mode && rt->fb.ops.set_focus_mode(mode) == 0) s_cam.focus = mode;
        break;
    }
    case B_LOCK:
        zvp_rec_lock_set_mode(&rt->rec_lock, (zvp_rec_lock_mode_t)i, now);
        break;
    case B_FRAME:
        frame_apply(rt, i > 0u, (uint8_t)(i > 0u ? i - 1u : 0u));
        break;
    default:
        break;
    }
    s_values_ms = now; /* give the camera time before the next readback */
    home_update();
}

static void on_opts_scroll(lv_event_t *e)
{
    (void)e;
    s_scroll_ms = zvp_monotonic_ms();
}

/* ---- widgets ------------------------------------------------------------ */

static lv_obj_t *home_btn(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
                          int32_t radius, lv_opa_t opa, lv_event_cb_t cb, uint32_t idx)
{
    lv_obj_t *b = lv_button_create(parent);
    zvp_ui_style_frameless_item(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, radius, 0);
    lv_obj_set_style_bg_color(b, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(b, opa, 0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(uintptr_t)idx);
    return b;
}

static void opts_rebuild(uint8_t which)
{
    if (s_opts_for == which) return;
    s_opts_for = which;
    lv_obj_clean(s_w.opts);
    memset(s_w.opt, 0, sizeof(s_w.opt));
    uint32_t n = opts_count(which);
    for (uint32_t i = 0u; i < n; ++i) {
        char buf[8];
        lv_obj_t *b = home_btn(s_w.opts, 0, 0, LV_SIZE_CONTENT, 44, 22, 0, on_opt, i);
        lv_obj_set_style_min_width(b, 56, 0);
        lv_obj_set_style_pad_hor(b, 8, 0);
        lv_obj_set_style_bg_color(b, HOME_GREY, 0);
        lv_obj_t *l = zvp_ui_make_label(b, opt_label(which, i, buf, sizeof(buf)),
                                        &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_center(l);
        s_w.opt[i] = b;
    }
}

static void on_strip(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    uint8_t which = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (which == B_LUT) {
        s_open = B_NONE;
        zvp_input_set_lut_drawer_open(&rt->input, true);
        zvp_runtime_handle_action_mask(ZVP_ACT_OPEN_LUT_DRAWER);
        return;
    }
    s_open = s_open == which ? B_NONE : which;
    s_gate_failed = false;
    home_update();
}

static void on_toggle(lv_event_t *e)
{
    (void)e;
    s_collapsed = !s_collapsed;
    s_open = B_NONE;
    home_update();
}

static void on_tile(lv_event_t *e)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    switch ((uintptr_t)lv_event_get_user_data(e)) {
    case T_FALSE:
        (void)zvp_color_cal_set_false_color(&rt->color_cal, !rt->color_cal.false_color, true,
                                            zvp_monotonic_ms());
        break;
    case T_GATE: {
        bool want = !zvp_ui_opengate_active(rt);
        zvp_ui_opengate_set(rt, want);
        s_gate_failed = want && !zvp_ui_opengate_active(rt);
        break;
    }
    case T_THIRDS: {
        /* The guide is drawn by the framing module, so it needs a frame to be on. */
        bool want = !(rt->aspect.enabled && rt->aspect.guide == ZVP_ASPECT_GUIDE_THIRDS);
        rt->aspect.guide = want ? ZVP_ASPECT_GUIDE_THIRDS : ZVP_ASPECT_GUIDE_NONE;
        frame_apply(rt, want || rt->aspect.enabled, rt->aspect.preset_idx);
        break;
    }
    case T_TEMP:
        rt->temp_display_enabled = !rt->temp_display_enabled;
        zvp_runtime_save_prefs();
        zvp_ui_refresh(&rt->ui);
        break;
    case T_DEXP:
        s_open = B_NONE;
        zvp_ui_dexp_toggle_arm(rt, "home");
        break;
    default:
        s_open = B_NONE;
        rt->input.menu_visible = true;
        zvp_runtime_handle_action_mask(ZVP_ACT_TOGGLE_MENU);
        return;
    }
    home_update();
}

static lv_obj_t *home_panel(lv_obj_t *scr, int32_t y, int32_t h, lv_opa_t opa)
{
    lv_obj_t *p = zvp_ui_make_panel(scr, 0, y, ZVP_SCREEN_WIDTH, h, opa);
    lv_obj_set_style_bg_color(p, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_radius(p, 0, 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

void zvp_ui_overlay_home_build(zvp_ui_t *ui, lv_obj_t *scr)
{
    (void)ui;
    memset(&s_w, 0, sizeof(s_w));
    s_opts_for = B_NONE;
    s_shown = false;

    static const char *const k_ico[B_COUNT] = {
        ICO_LUT, NULL, NULL, NULL, ICO_LOCK, ICO_FRAME, ICO_MORE,
    };
    static const char *const k_name[B_COUNT] = {
        "LUT", ZVP_ES("Modo", "Mode"), ZVP_ES("Perfil", "Profile"), ZVP_ES("Enfoque", "Focus"),
        ZVP_ES("Bloqueo", "Lock"), ZVP_ES("Encuadre", "Frame"), ZVP_ES("Más", "More"),
    };
    s_w.strip = home_panel(scr, HOME_STRIP_Y, HOME_STRIP_H, HOME_OPA);
    for (uint32_t i = 0u; i < B_COUNT; ++i) {
        lv_obj_t *b = home_btn(s_w.strip, 19 + 86 * (int32_t)i, 0, 86, HOME_STRIP_H, 12, 0,
                               on_strip, i);
        lv_obj_t *c = lv_obj_create(b);
        lv_obj_set_size(c, 46, 46);
        lv_obj_align(c, LV_ALIGN_TOP_MID, 0, 6);
        lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(c, ZVP_COLOR_BG_BLACK, 0);
        lv_obj_set_style_bg_opa(c, HOME_OPA, 0);
        lv_obj_set_style_border_width(c, 0, 0);
        lv_obj_set_style_pad_all(c, 0, 0);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        s_w.circle[i] = c;
        s_w.ico[i] = zvp_ui_make_label(c, k_ico[i] ? k_ico[i] : "",
                                       k_ico[i] ? &zvp_font_home_icons : &zvp_font_home16,
                                       ZVP_COLOR_WHITE);
        lv_obj_center(s_w.ico[i]);
        lv_obj_t *n = zvp_ui_make_label(b, k_name[i], &zvp_font_home16, ZVP_COLOR_WHITE);
        lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 56);
    }

    s_w.opts = lv_obj_create(scr);
    lv_obj_set_size(s_w.opts, LV_SIZE_CONTENT, HOME_OPTS_H);
    lv_obj_set_style_max_width(s_w.opts, 632, 0);
    lv_obj_align(s_w.opts, LV_ALIGN_TOP_MID, 0, HOME_OPTS_Y);
    lv_obj_set_style_radius(s_w.opts, HOME_OPTS_H / 2, 0);
    lv_obj_set_style_bg_color(s_w.opts, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_w.opts, HOME_OPA, 0);
    lv_obj_set_style_border_width(s_w.opts, 0, 0);
    lv_obj_set_style_pad_all(s_w.opts, 4, 0);
    lv_obj_set_style_pad_column(s_w.opts, 0, 0);
    lv_obj_set_flex_flow(s_w.opts, LV_FLEX_FLOW_ROW);
    lv_obj_set_scroll_dir(s_w.opts, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(s_w.opts, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_w.opts, on_opts_scroll, LV_EVENT_SCROLL, NULL);

    static const char *const k_tile[T_COUNT] = {
        ZVP_ES("Falso color", "False color"), "Open gate", ZVP_ES("Tercios", "Thirds"),
        ZVP_ES("Temperatura", "Temperature"), ZVP_ES("Doble exposición", "Double exposure"),
        ZVP_ES("Todos los ajustes", "All settings"),
    };
    s_w.panel = home_panel(scr, 0, HOME_STRIP_Y, 0xDD);
    lv_obj_t *title = zvp_ui_make_label(s_w.panel, ZVP_ES("Más funciones", "More tools"),
                                        &zvp_font_zh24, ZVP_COLOR_WHITE);
    lv_obj_set_pos(title, 20, 18);
    lv_obj_t *x = home_btn(s_w.panel, 580, 8, 48, 48, 24, 0, on_strip, B_MORE);
    lv_obj_center(zvp_ui_make_label(x, ICO_CLOSE, &zvp_font_home_icons, ZVP_COLOR_WHITE));
    for (uint32_t i = 0u; i < T_COUNT; ++i) {
        lv_obj_t *t = home_btn(s_w.panel, 16 + 206 * (int32_t)(i % 3u), 66 + 134 * (int32_t)(i / 3u),
                               196, 124, 18, LV_OPA_COVER, on_tile, i);
        lv_obj_set_style_bg_color(t, HOME_GREY, 0);
        lv_obj_set_pos(zvp_ui_make_label(t, k_tile[i], &zvp_font_zh18, ZVP_COLOR_WHITE), 16, 16);
        s_w.tile_val[i] = zvp_ui_make_label(t, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
        lv_obj_set_pos(s_w.tile_val[i], 16, 84);
        s_w.tile[i] = t;
    }

    s_w.chip_lut = home_btn(scr, 16, HOME_CHIP_Y, LV_SIZE_CONTENT, HOME_CHIP_H, 20, HOME_OPA,
                            on_strip, B_LUT);
    lv_obj_set_style_pad_hor(s_w.chip_lut, 16, 0);
    s_w.lbl_lut = zvp_ui_make_label(s_w.chip_lut, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_center(s_w.lbl_lut);

    s_w.chip_tog = home_btn(scr, 0, 0, LV_SIZE_CONTENT, HOME_CHIP_H, 20, HOME_OPA, on_toggle, 0u);
    lv_obj_align(s_w.chip_tog, LV_ALIGN_TOP_RIGHT, -16, HOME_CHIP_Y);
    lv_obj_set_style_pad_hor(s_w.chip_tog, 12, 0);
    lv_obj_set_style_pad_column(s_w.chip_tog, 8, 0);
    lv_obj_set_flex_flow(s_w.chip_tog, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_w.chip_tog, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    s_w.lbl_temp = zvp_ui_make_label(s_w.chip_tog, "", &zvp_font_zh18, ZVP_COLOR_WHITE);
    s_w.lbl_tog = zvp_ui_make_label(s_w.chip_tog, ICO_HIDE, &zvp_font_home_icons, ZVP_COLOR_WHITE);

    lv_obj_t *const top[] = {s_w.strip, s_w.opts, s_w.panel, s_w.chip_lut, s_w.chip_tog};
    for (size_t i = 0u; i < sizeof(top) / sizeof(top[0]); ++i) {
        lv_obj_add_flag(top[i], LV_OBJ_FLAG_HIDDEN);
    }
}

/* ---- state -------------------------------------------------------------- */

static void set_button(uint32_t i, const char *txt, bool active)
{
    bool open = s_open == i;
    if (txt) zvp_ui_set_label_if_changed(s_w.ico[i], txt);
    zvp_ui_set_bg_color_if_changed(s_w.circle[i], open ? HOME_YELLOW : ZVP_COLOR_BG_BLACK);
    zvp_ui_set_bg_opa_if_changed(s_w.circle[i], open ? LV_OPA_COVER : HOME_OPA);
    zvp_ui_set_text_color_if_changed(s_w.ico[i], open     ? ZVP_COLOR_BG_BLACK
                                                 : active ? HOME_YELLOW
                                                          : ZVP_COLOR_WHITE);
}

static void set_tile(uint32_t i, bool on, const char *txt)
{
    zvp_ui_set_bg_color_if_changed(s_w.tile[i], on ? HOME_YELLOW : HOME_GREY);
    lv_color_t col = on ? ZVP_COLOR_BG_BLACK : ZVP_COLOR_WHITE;
    zvp_ui_set_text_color_if_changed(lv_obj_get_child(s_w.tile[i], 0), col);
    zvp_ui_set_text_color_if_changed(s_w.tile_val[i], col);
    zvp_ui_set_label_if_changed(s_w.tile_val[i], txt ? txt : on ? ZVP_ES("Sí", "On") : ZVP_ES("No", "Off"));
}

static void home_refresh(const zvp_runtime_t *rt)
{
    char buf[48], tmp[8];
    uint32_t sel = rt->lut.active_sel;
    bool lut_on = sel > 0u && sel < rt->lut.num_slots;

    set_button(B_LUT, NULL, lut_on);
    int mode = opt_current(B_MODE, rt);
    set_button(B_MODE, mode >= 0 ? opt_label(B_MODE, (uint32_t)mode, tmp, sizeof(tmp)) : "Auto", false);
    set_button(B_PP, s_cam.pp >= 0 ? opt_label(B_PP, (uint32_t)s_cam.pp, tmp, sizeof(tmp)) : "--",
               s_cam.pp > 0);
    int focus = opt_current(B_FOCUS, rt);
    set_button(B_FOCUS, focus >= 0 ? opt_label(B_FOCUS, (uint32_t)focus, tmp, sizeof(tmp)) : "--", false);
    set_button(B_LOCK, NULL, rt->rec_lock.mode != ZVP_REC_LOCK_OFF);
    set_button(B_FRAME, NULL, rt->aspect.enabled);
    set_button(B_MORE, NULL, false);

    if (opts_count(s_open) > 0u) {
        bool fresh = s_opts_for != s_open;
        opts_rebuild(s_open);
        int cur = opt_current(s_open, rt);
        for (uint32_t i = 0u; i < opts_count(s_open); ++i) {
            bool on = (int)i == cur;
            zvp_ui_set_bg_opa_if_changed(s_w.opt[i], on ? LV_OPA_COVER : LV_OPA_TRANSP);
            zvp_ui_set_text_color_if_changed(lv_obj_get_child(s_w.opt[i], 0),
                                             on ? HOME_YELLOW : ZVP_COLOR_WHITE);
        }
        if (fresh) {
            lv_obj_scroll_to_x(s_w.opts, 0, LV_ANIM_OFF);
            if (cur >= 0) lv_obj_scroll_to_view(s_w.opt[cur], LV_ANIM_OFF);
        }
    }

    set_tile(T_FALSE, rt->color_cal.false_color, NULL);
    set_tile(T_GATE, zvp_ui_opengate_active(rt),
             s_gate_failed ? ZVP_ES("Pon el vídeo en HD", "Set video to HD") : NULL);
    set_tile(T_THIRDS, rt->aspect.enabled && rt->aspect.guide == ZVP_ASPECT_GUIDE_THIRDS, NULL);
    set_tile(T_TEMP, rt->temp_display_enabled, NULL);
    set_tile(T_DEXP, zvp_dexp_is_active(&rt->dexp), NULL);
    set_tile(T_MENU, false, ZVP_ES("Abrir", "Open"));

    if (lut_on) {
        const char *name = rt->lut.look_names[sel];
        snprintf(buf, sizeof(buf), "LUT  %s", name);
        for (char *p = buf; *p; ++p) {
            if (*p == '_') *p = ' ';
        }
    } else {
        snprintf(buf, sizeof(buf), "%s", ZVP_ES("Sin LUT", "No LUT"));
    }
    zvp_ui_set_label_if_changed(s_w.lbl_lut, buf);
    zvp_ui_set_text_color_if_changed(s_w.lbl_lut, lut_on ? HOME_YELLOW : ZVP_COLOR_WHITE);

    bool temp = rt->temp_display_enabled && rt->temp_valid && rt->temp_box_c10 >= 0;
    if (temp) {
        snprintf(buf, sizeof(buf), "%d°C", rt->temp_box_c10 / 10);
        zvp_ui_set_label_if_changed(s_w.lbl_temp, buf);
        zvp_ui_set_text_color_if_changed(s_w.lbl_temp, rt->temp_box_c10 >= 600 ? ZVP_COLOR_DANGER_RED
                                                       : rt->temp_box_c10 >= 500 ? ZVP_COLOR_FOCUS_AMBER
                                                                                 : ZVP_COLOR_WHITE);
    }
    zvp_ui_set_hidden_if_changed(s_w.lbl_temp, !temp);
    zvp_ui_set_label_if_changed(s_w.lbl_tog, s_collapsed ? ICO_SHOW : ICO_HIDE);
}

bool zvp_ui_overlay_home_ready(void)
{
    return s_cam.standby;
}

bool zvp_ui_overlay_home_animating(uint64_t now_ms)
{
    return s_shown && s_scroll_ms != 0u && now_ms - s_scroll_ms < 400u;
}

void zvp_ui_overlay_home_sync(zvp_ui_t *ui, bool show, zvp_runtime_t *rt)
{
    (void)ui;
    if (!s_w.strip || (!show && !s_shown)) return;
    s_shown = show;
    if (!show) s_open = B_NONE;
    bool full = show && !s_collapsed;
    bool more = full && s_open == B_MORE;
    bool opts = full && opts_count(s_open) > 0u;
    if (show) home_refresh(rt);
    zvp_ui_set_hidden_if_changed(s_w.strip, !full);
    zvp_ui_set_hidden_if_changed(s_w.opts, !opts);
    zvp_ui_set_hidden_if_changed(s_w.panel, !more);
    zvp_ui_set_hidden_if_changed(s_w.chip_lut, !full || more);
    zvp_ui_set_hidden_if_changed(s_w.chip_tog, !show || more);
    lv_obj_update_layout(s_w.strip);

    /* Only these rectangles take touches; everything else still reaches Sony's touch AF. */
    int16_t top = more ? 0 : opts ? HOME_OPTS_Y : HOME_STRIP_Y;
    zvp_input_set_extra_float(&rt->input, ZVP_INPUT_HOME_FLOAT, full, 0, top, ZVP_SCREEN_WIDTH,
                              (int16_t)(HOME_STRIP_Y + HOME_STRIP_H - top));
    zvp_input_set_extra_float(&rt->input, ZVP_INPUT_HOME_FLOAT + 1u, full && !more, 16, HOME_CHIP_Y,
                              (int16_t)lv_obj_get_width(s_w.chip_lut), HOME_CHIP_H);
    int32_t tw = lv_obj_get_width(s_w.chip_tog);
    zvp_input_set_extra_float(&rt->input, ZVP_INPUT_HOME_FLOAT + 2u, show && !more,
                              (int16_t)(ZVP_SCREEN_WIDTH - 16 - tw), HOME_CHIP_Y, (int16_t)tw,
                              HOME_CHIP_H);
    zvp_ui_overlay_status_redraw_request();
}

/* UI thread, every animation tick. Reads the camera and redraws only on a change. */
void zvp_ui_overlay_home_tick(zvp_runtime_t *rt, uint64_t now_ms)
{
    if (s_poll_ms != 0u && now_ms - s_poll_ms < HOME_POLL_MS) return;
    s_poll_ms = now_ms;

    home_cam_t c = s_cam;
    zvp_shoot_state_t ss = {0};
    zvp_bridge_read_shoot_state(&ss);
    c.standby = ss.valid && !ss.camera_menu && !ss.playback && !ss.recording &&
                !zvp_runtime_is_power_quiescing() && !zvp_runtime_native_ui_open();
    if (c.standby && s_shown && (s_values_ms == 0u || now_ms - s_values_ms >= HOME_VALUES_MS)) {
        s_values_ms = now_ms;
        zvp_fb_lens_info_t lens;
        if (!zvp_bridge_exp_mode_read(&c.mode)) c.mode = 0;
        if (!zvp_bridge_picture_profile_read(&c.pp)) c.pp = -1;
        c.focus = rt->fb.ops.read_lens_info && rt->fb.ops.read_lens_info(&lens) == 0 &&
                  lens.focus_mode_valid ? (int)lens.focus_mode : -1;
    }
    if (c.standby != s_cam.standby || c.mode != s_cam.mode || c.pp != s_cam.pp ||
        c.focus != s_cam.focus) {
        s_cam = c;
        home_update();
    }
}
#endif /* ZVP_FEAT_HOME */
