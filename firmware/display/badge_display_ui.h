/* Included in lvgl_ui.c after ble_on/off, kp_set_one/menu and the battery gate.
 * Only the UI task calls LVGL. BLE RX decodes one bounded request straight into the
 * mailbox while it is free; the UI task renders from it and only then frees it.
 * No request or card (up to ~370 bytes) is copied onto either task's stack. */
#include "badge_display_protocol.h"
volatile u8 g_badge_display_mode;
static volatile u8 bd_pending;
static bd_request bd_mailbox;
static uint16_t bd_revision;
static lv_obj_t *bd_screen, *bd_title, *bd_body, *bd_footer, *bd_bar, *bd_fill, *bd_back;
extern void badge_display_reply(const u8 *data, u16 len);

#ifndef BADGE_TITLE_FONT
/* Without the system overlay's flash font pack (badge_fonts.h): ASCII only.
 * Upstream strips the 36px font to ASCII 32..90. Fall back to the complete
 * 14px ASCII font for lowercase/punctuation rather than losing glyphs. */
static const lv_font_t *bd_title_font(const char *title)
{
    for (; *title; ++title) if ((unsigned char)*title > 90) return &lv_font_montserrat_14;
    return &lv_font_montserrat_36;
}
static const lv_font_t *bd_text_font(void) { return &lv_font_montserrat_14; }
static int bd_glyph(uint32_t c) { return bd_ascii_glyph(c); }
static uint16_t bd_font_id(void) { return 0; }
#endif

static void bd_ack(uint8_t version, uint8_t op, uint16_t seq, uint8_t status, int hello)
{
    uint8_t p[14] = {'B', 'D', version, (uint8_t)(op | 0x80),
                    (uint8_t)seq, (uint8_t)(seq >> 8), status};
    uint16_t font = bd_font_id();
    unsigned n = 9;
    p[7] = (uint8_t)bd_revision; p[8] = (uint8_t)(bd_revision >> 8);
    if (hello && status == BD_OK && version == 1) {
        p[7] = 0x68; p[8] = 1; p[9] = 0x68; p[10] = 1; /* 360 x 360 LE */
        p[11] = BD_TITLE_MAX; p[12] = BD_BODY_MAX; p[13] = BD_FOOTER_MAX;
        n = 14;
    } else if (hello && status == BD_OK) {
        /* v2: limits, flags, font pack id (CRC16; 0 = ASCII only). */
        p[7] = BD2_TITLE_MAX; p[8] = BD2_BODY_MAX; p[9] = BD2_FOOTER_MAX;
        p[10] = font ? BD_FLAG_UNICODE : 0; p[11] = (uint8_t)font; p[12] = (uint8_t)(font >> 8);
        n = 13;
    }
    /* Every reply frame is at most 20 bytes, even at the default ATT MTU 23. */
    badge_display_reply(p, (u16)n);
}

/* Called by the BLE task, never by LVGL. Validate, claim the free mailbox, decode
 * into it, then publish. The UI task reads the mailbox only while bd_pending is set. */
int badge_display_command(u8 cmd, const u8 *p, u16 n)
{
    int status, claimed = 0;
    uint8_t op, version;
    uint16_t seq;
    if (cmd != BD_CMD) return 0;
    /* Do not answer unrelated vendor 0x90 payloads. */
    if (n < 6 || p[0] != 'B' || p[1] != 'D') return 1;
    version = p[2] >= 1 && p[2] <= BD_VERSION_MAX ? p[2] : BD_VERSION;
    op = p[3]; seq = (uint16_t)p[4] | ((uint16_t)p[5] << 8);
    status = bd_decode_ex(p, n, NULL, bd_glyph);
    if (status == BD_OK) {
        OS_SR_ALLOC();
        OS_ENTER_CRITICAL();
        if (!g_badge_display_mode) status = BD_INACTIVE;
        else if (bd_pending) status = BD_BUSY;
        else claimed = 1;
        OS_EXIT_CRITICAL();
    }
    if (claimed) {
        bd_decode_ex(p, n, &bd_mailbox, bd_glyph); /* already validated */
        OS_SR_ALLOC();
        OS_ENTER_CRITICAL();
        if (g_badge_display_mode) bd_pending = 1; else status = BD_INACTIVE;
        OS_EXIT_CRITICAL();
    }
    if (status != BD_OK) bd_ack(version, op, seq, (uint8_t)status, 0);
    return 1;
}

#ifdef LVGL_VERSION_MAJOR /* real LVGL only; the native test stubs have no fonts */
#include "badge_swami_font.h"
#define BD_SWAMI 1
#endif
#ifdef BD_SWAMI
/* SWAMI: a title made only of digits and at most one '|' is drawn with the
 * compiled-in large digits; '|' becomes a caret bar in the accent colour. */
static lv_obj_t *bd_num, *bd_caret;

static void bd_swami_render(const bd_card *c)
{
    char digits[BD2_TITLE_MAX + 1];
    const char *t = c->title;
    int n = 0, caret = -1, top, base, x;
    const lv_font_t *f;
    lv_font_glyph_dsc_t g;
    lv_point_t all, pre;
    for (; *t; ++t) {
        if (*t >= '0' && *t <= '9') digits[n++] = *t;
        else if (*t == '|' && caret < 0) caret = n;
        else { n = -1; break; }
    }
    if (n <= 0 || n > 8) {
        lv_obj_add_flag(bd_num, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(bd_caret, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(bd_title, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    digits[n] = 0;
    f = n <= 4 ? bsw_big() : bsw_small();
    lv_obj_add_flag(bd_title, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_font(bd_num, f, 0);
    lv_obj_set_style_text_color(bd_num, lv_color_hex(c->foreground), 0);
    lv_label_set_text(bd_num, digits);
    lv_obj_clear_flag(bd_num, LV_OBJ_FLAG_HIDDEN);
    if (caret < 0) { lv_obj_add_flag(bd_caret, LV_OBJ_FLAG_HIDDEN); return; }
    lv_txt_get_size(&all, digits, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    digits[caret] = 0;
    lv_txt_get_size(&pre, digits, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (caret == 0) pre.x = 0;
    lv_font_get_glyph_dsc(f, &g, '0', 0);
    base = 180 - f->line_height / 2 + f->line_height - f->base_line; /* baseline of the centred label */
    top = base - (g.ofs_y + g.box_h) - 6;
    x = (360 - all.x) / 2 + pre.x;
    lv_obj_set_size(bd_caret, 5, g.box_h + 12);
    lv_obj_set_pos(bd_caret, x - 2, top);
    lv_obj_set_style_bg_color(bd_caret, lv_color_hex(c->accent), 0);
    lv_obj_clear_flag(bd_caret, LV_OBJ_FLAG_HIDDEN);
}
#endif

static void bd_render(const bd_card *c)
{
    lv_obj_t *labels[3] = {bd_title, bd_body, bd_footer};
    int i;
    lv_obj_set_style_text_font(bd_title, bd_title_font(c->title), 0);
    lv_obj_set_style_bg_color(bd_screen, lv_color_hex(c->background), 0);
    for (i = 0; i < 3; ++i)
        lv_obj_set_style_text_color(labels[i], lv_color_hex(c->foreground), 0);
    lv_label_set_text(bd_title, c->title);
    lv_label_set_text(bd_body, c->body);
    lv_label_set_text(bd_footer, c->footer);
    lv_obj_set_style_bg_color(bd_fill, lv_color_hex(c->accent), 0);
    if (c->progress == 255) lv_obj_add_flag(bd_bar, LV_OBJ_FLAG_HIDDEN);
    else {
        lv_obj_clear_flag(bd_bar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(bd_fill, 220 * c->progress / 100);
        if (c->progress == 0) lv_obj_add_flag(bd_fill, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(bd_fill, LV_OBJ_FLAG_HIDDEN);
    }
#ifdef BD_SWAMI
    bd_swami_render(c);
#endif
}

static void badge_display_tick(void)
{
    uint8_t version, op;
    uint16_t seq;
    int ready;
    {
        OS_SR_ALLOC();
        OS_ENTER_CRITICAL();
        ready = g_badge_display_mode && bd_pending;
        OS_EXIT_CRITICAL();
    }
    if (!ready) return;
    /* The BLE task never writes the mailbox while bd_pending is set. */
    version = bd_mailbox.version; op = bd_mailbox.op; seq = bd_mailbox.seq;
    if (op == BD_CLEAR) {
        memset(&bd_mailbox.card, 0, sizeof(bd_mailbox.card));
        bd_mailbox.card.progress = 255;
    }
    if (op == BD_CARD || op == BD_CLEAR) {
        bd_render(&bd_mailbox.card); ++bd_revision;
        lv_disp_trig_activity(NULL);   /* a new text restarts the auto-sleep countdown */
    }
    {
        OS_SR_ALLOC();
        OS_ENTER_CRITICAL();
        bd_pending = 0;
        OS_EXIT_CRITICAL();
    }
    bd_ack(version, op, seq, BD_OK, op == BD_HELLO);
}

/* Touch pad: finger strokes on the Display screen go to the host as unsolicited
 * BD events (RAM only, nothing stored). Frame: 'B','D',2,BD_EV_TOUCH, seq LE16,
 * kind (0 down / 1 move / 2 up / 3 Button 2 in SWAMI), x LE16, y LE16 = 11 bytes.
 * Called by the UI task. */
#define BD_EV_TOUCH 0x20
#define BD_TRAIL 6 /* fading dots behind the finger marker */
static uint16_t bd_touch_seq;
static lv_point_t bd_touch_last;
static lv_obj_t *bd_dot, *bd_trail[BD_TRAIL];
static lv_point_t bd_trail_pt[BD_TRAIL];
static uint8_t bd_trail_n;

/* Trail: dot i sits where the marker was i+1 moves ago, smaller and fainter. */
static void bd_trail_update(lv_point_t pt, int reset)
{
    int i;
    if (reset) bd_trail_n = 0;
    else {
        for (i = BD_TRAIL - 1; i > 0; --i) bd_trail_pt[i] = bd_trail_pt[i - 1];
        bd_trail_pt[0] = bd_touch_last;
        if (bd_trail_n < BD_TRAIL) ++bd_trail_n;
    }
    for (i = 0; i < BD_TRAIL; ++i) {
        int r = 6 - i;
        if (i < bd_trail_n) {
            lv_obj_set_pos(bd_trail[i], bd_trail_pt[i].x - r, bd_trail_pt[i].y - r);
            lv_obj_clear_flag(bd_trail[i], LV_OBJ_FLAG_HIDDEN);
        } else lv_obj_add_flag(bd_trail[i], LV_OBJ_FLAG_HIDDEN);
    }
    (void)pt;
}

static void bd_touch_send(uint8_t kind, lv_point_t pt)
{
    uint8_t p[11];
    if (pt.x < 0) pt.x = 0;
    if (pt.x > 359) pt.x = 359;
    if (pt.y < 0) pt.y = 0;
    if (pt.y > 359) pt.y = 359;
    p[0] = 'B'; p[1] = 'D'; p[2] = 2; p[3] = BD_EV_TOUCH;
    p[4] = (uint8_t)bd_touch_seq; p[5] = (uint8_t)(bd_touch_seq >> 8);
    p[6] = kind;
    p[7] = (uint8_t)pt.x; p[8] = (uint8_t)(pt.x >> 8);
    p[9] = (uint8_t)pt.y; p[10] = (uint8_t)(pt.y >> 8);
    ++bd_touch_seq;
    badge_display_reply(p, (u16)sizeof(p));
}

static void bd_touch_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_point_t pt;
    lv_indev_t *indev = lv_indev_get_act();
    if (!g_badge_display_mode) return;
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        bd_touch_send(2, bd_touch_last);
        lv_obj_add_flag(bd_dot, LV_OBJ_FLAG_HIDDEN);
        bd_trail_update(bd_touch_last, 1);
        return;
    }
    if (!indev) return;
    lv_indev_get_point(indev, &pt);
    if (code == LV_EVENT_PRESSED) {
        bd_touch_send(0, pt);
        bd_trail_update(pt, 1);
    } else if (code == LV_EVENT_PRESSING) {
        int dx = pt.x - bd_touch_last.x, dy = pt.y - bd_touch_last.y;
        if (dx * dx + dy * dy < 9) return; /* < 3 px: skip, keeps BLE traffic low */
        bd_touch_send(1, pt);
        bd_trail_update(pt, 0);
    } else return;
    bd_touch_last = pt;
    lv_obj_set_pos(bd_dot, pt.x - 8, pt.y - 8);
    lv_obj_clear_flag(bd_dot, LV_OBJ_FLAG_HIDDEN);
}

/* SWAMI: Button 1 puts the badge to sleep; the main loop does the LCD work. */
static volatile u8 bd_sleep_req;

static void display_back_cb(lv_event_t *e)
{
    (void)e;
    bd_sleep_req = 1;
    {
        OS_SR_ALLOC(); OS_ENTER_CRITICAL();
        g_badge_display_mode = 0; bd_pending = 0;
        OS_EXIT_CRITICAL();
    }
    ble_off();
    lv_scr_load(g_menu_scr); kp_set_menu();
}

static lv_obj_t *bd_label(int y, int height)
{
    lv_obj_t *label = lv_label_create(bd_screen);
    lv_obj_set_size(label, 240, height);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    return label;
}

static void display_open_cb(lv_event_t *e)
{
    bd_card *waiting = &bd_mailbox.card;
    (void)e;
    if (badge_ble_battery_gate()) return;
    if (!bd_screen) {
        bd_screen = lv_obj_create(NULL);
        lv_obj_clear_flag(bd_screen, LV_OBJ_FLAG_SCROLLABLE);
        bd_title = bd_label(144, 72); /* centred: the host shows the number here */ /* bd_render below selects the title font. */
        bd_body = bd_label(222, 56); bd_footer = bd_label(282, 44);
        lv_obj_set_style_text_font(bd_body, bd_text_font(), 0);
        lv_obj_set_style_text_font(bd_footer, bd_text_font(), 0);
        /* Basic objects: upstream disables LV_USE_BAR to save code space. */
        bd_bar = lv_obj_create(bd_screen);
        lv_obj_remove_style_all(bd_bar);
        lv_obj_set_style_bg_opa(bd_bar, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(bd_bar, lv_color_hex(0x303840), 0);
        lv_obj_clear_flag(bd_bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(bd_bar, 220, 12);
        lv_obj_align(bd_bar, LV_ALIGN_TOP_MID, 0, 218);
        bd_fill = lv_obj_create(bd_bar);
        lv_obj_remove_style_all(bd_fill);
        lv_obj_set_style_bg_opa(bd_fill, LV_OPA_COVER, 0);
        lv_obj_set_size(bd_fill, 0, 12);
        /* The whole screen is the touch pad; the bar must not swallow presses. */
        lv_obj_clear_flag(bd_bar, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(bd_fill, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(bd_screen, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(bd_screen, bd_touch_cb, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(bd_screen, bd_touch_cb, LV_EVENT_PRESSING, NULL);
        lv_obj_add_event_cb(bd_screen, bd_touch_cb, LV_EVENT_RELEASED, NULL);
        lv_obj_add_event_cb(bd_screen, bd_touch_cb, LV_EVENT_PRESS_LOST, NULL);
        /* Finger marker: one small dot, hidden while not touching. */
        bd_dot = lv_obj_create(bd_screen);
        lv_obj_remove_style_all(bd_dot);
        lv_obj_set_style_bg_opa(bd_dot, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(bd_dot, lv_color_hex(0x00c8a0), 0);
        lv_obj_set_style_radius(bd_dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_size(bd_dot, 16, 16);
        lv_obj_clear_flag(bd_dot, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(bd_dot, LV_OBJ_FLAG_HIDDEN);
        {
            static const uint8_t opa[BD_TRAIL] = {200, 160, 120, 90, 60, 40};
            int i;
            for (i = 0; i < BD_TRAIL; ++i) {
                lv_obj_t *t = bd_trail[i] = lv_obj_create(bd_screen);
                lv_obj_remove_style_all(t);
                lv_obj_set_style_bg_opa(t, opa[i], 0);
                lv_obj_set_style_bg_color(t, lv_color_hex(0x00c8a0), 0);
                lv_obj_set_style_radius(t, LV_RADIUS_CIRCLE, 0);
                lv_obj_set_size(t, 12 - 2 * i, 12 - 2 * i);
                lv_obj_clear_flag(t, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_add_flag(t, LV_OBJ_FLAG_HIDDEN);
            }
        }
#ifdef BD_SWAMI
        bd_num = lv_label_create(bd_screen);
        lv_obj_align(bd_num, LV_ALIGN_CENTER, 0, 0);
        lv_obj_add_flag(bd_num, LV_OBJ_FLAG_HIDDEN);
        bd_caret = lv_obj_create(bd_screen);
        lv_obj_remove_style_all(bd_caret);
        lv_obj_set_style_bg_opa(bd_caret, LV_OPA_COVER, 0);
        lv_obj_clear_flag(bd_caret, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(bd_caret, LV_OBJ_FLAG_HIDDEN);
#endif
        bd_back = lv_btn_create(bd_screen);
        lv_obj_set_size(bd_back, 1, 1);
        lv_obj_set_style_opa(bd_back, LV_OPA_TRANSP, 0);
        lv_obj_add_event_cb(bd_back, display_back_cb, LV_EVENT_SHORT_CLICKED, NULL);
    }
    /* Display mode is off here, so the BLE task cannot claim the mailbox: reuse it
     * as scratch for the waiting card instead of a ~370-byte stack copy. */
    memset(waiting, 0, sizeof(*waiting));
    /* SWAMI: a clean black screen; only the finger marker and the host's number. */
    waiting->background = 0x000000; waiting->foreground = 0xffffff;
    waiting->accent = 0x00c8a0; waiting->progress = 255;
    bd_render(waiting);
    g_badge_mouse_mode = 0;
    { extern void rcsp_hid_att_require_encryption(u8 on); rcsp_hid_att_require_encryption(0); }
    bd_pending = 0; g_badge_display_mode = 1;
    ble_on(); lv_scr_load(bd_screen); kp_set_one(bd_back);
}
