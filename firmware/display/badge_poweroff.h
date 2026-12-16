/* badge_poweroff.h -- real power-off (SDK soft power-off) from Settings. Included once by
 * lvgl_main.c after badge_display_ui.h. No flash layout, OTA, charge or LCD sequence changes.
 *
 * EXPERIMENTAL: upstream's attempt stopped the badge but the button never started it again.
 * Differences here (hypotheses, docs/hypotheses.md 2026-12-16):
 *  - the key line is idle for 0.5 s first (a held key gives no falling edge afterwards);
 *  - PB7 is taken back from the ADC and made a digital input with a 100K pull-up; with the
 *    10K pull-up of key_wakeup.c a pressed button (7-22K to ground) is not a valid low;
 *  - "Test" also arms the RTC alarm, so the badge may start by itself after 3 minutes.
 * If nothing starts it: USB power, then disconnecting the battery. */
#ifndef BADGE_POWEROFF_H
#define BADGE_POWEROFF_H
#include "asm/power_interface.h"
#include "gpio.h"
#include "gpadc.h"
#include "rtc/rtc.h"

#define BP_KEY_PIN IO_PORTB_07
#define BP_TEST_MINUTES 3
#define BP_OFF 1
#define BP_TEST 2

static volatile u8 bp_request;      /* set by the buttons, served by the main loop */
static lv_obj_t *bp_screen, *bp_note, *bp_keytgt;

static void bp_key_wake(P33_IO_WKUP_EDGE edge) { (void)edge; }

static const struct _p33_io_wakeup_config bp_wakeup = {
    .pullup_down_mode = PORT_INPUT_PULLUP_100K,
    .filter           = PORT_FLT_DISABLE,
    .edge             = FALLING_EDGE,
    .gpio             = BP_KEY_PIN,
    .callback         = bp_key_wake,
};

/* UI task, main loop only. Does not return when the power-off works. */
static void badge_power_off(u8 kind)
{
    extern volatile u8 g_badge_adkey_kv;
    extern void alarm_hw_set_sw(u8 sw);
    extern void alarm_hw_write_time(struct sys_time *time, u8 sw);
    extern void rtc_calculate_next_few_min(struct sys_time *cur, struct sys_time *out, u8 min);
    int quiet = 0;
    if (g_badge_update_active || g_on_update_scr || badge_usb_online()) return;
    ble_off();
    badge_lock_enter();                        /* screen and touch off, the normal way */
    while (quiet < 25) {                       /* 0.5 s without any key */
        os_time_dly(2);
        quiet = g_badge_adkey_kv == NO_KEY ? quiet + 1 : 0;
    }
    if (kind == BP_TEST) {
        struct sys_time now, at;
        memset(&now, 0, sizeof(now)); memset(&at, 0, sizeof(at));
        rtc_read_time(&now);
        rtc_calculate_next_few_min(&now, &at, BP_TEST_MINUTES);
        alarm_hw_write_time(&at, 1);
    } else {
        alarm_hw_set_sw(0);
    }
    adc_delete_ch(adc_io2ch(BP_KEY_PIN));      /* the key scan must not touch PB7 again */
    p33_io_wakeup_enable(BP_KEY_PIN, 0);
    p33_io_wakeup_port_uninit(BP_KEY_PIN);
    p33_io_wakeup_port_init(&bp_wakeup);
    gpio_set_mode(IO_PORT_SPILT(BP_KEY_PIN), PORT_INPUT_PULLUP_100K);
    os_time_dly(2);                            /* let the line settle high before arming */
    p33_io_wakeup_enable(BP_KEY_PIN, 1);
    power_set_soft_poweroff();
    /* Still running: stop ticking, so the UI watchdog resets the badge in about a minute. */
    for (;;) os_time_dly(10);
}

static void bp_back_cb(lv_event_t *e)
{
    (void)e;
    lv_scr_load(g_settings_scr); kp_set_settings();
}

static void bp_off_cb(lv_event_t *e)
{
    if (badge_usb_online()) { lv_label_set_text(bp_note, "Unplug USB first"); return; }
    bp_request = (u8)(uintptr_t)lv_event_get_user_data(e);
}

static void bp_button(const char *text, int y, u32 color, lv_event_cb_t cb, u8 kind)
{
    lv_obj_t *b = lv_btn_create(bp_screen), *l;
    lv_obj_set_size(b, 240, 56);
    lv_obj_align(b, LV_ALIGN_TOP_MID, 0, y);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_SHORT_CLICKED, (void *)(uintptr_t)kind);
    l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
}

/* Settings -> "Power off": a second screen, so one stray tap never switches the badge off. */
static void bp_open_cb(lv_event_t *e)
{
    (void)e;
    if (!bp_screen) {
        bp_screen = lv_obj_create(NULL);
        lv_obj_clear_flag(bp_screen, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(bp_screen, lv_color_black(), 0);
        bp_note = lv_label_create(bp_screen);
        lv_obj_set_width(bp_note, 220);
        lv_obj_set_style_text_align(bp_note, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(bp_note, lv_color_white(), 0);
        lv_obj_align(bp_note, LV_ALIGN_TOP_MID, 0, 34);
        bp_button("Test (3 min)", 92, 0x2060c0, bp_off_cb, BP_TEST);
        bp_button("Power off", 166, 0xa02020, bp_off_cb, BP_OFF);
        bp_button("< Back", 256, 0x404040, bp_back_cb, 0);
        bp_keytgt = lv_btn_create(bp_screen);  /* Button 1 = back, like the other screens */
        lv_obj_set_size(bp_keytgt, 1, 1);
        lv_obj_set_style_opa(bp_keytgt, LV_OPA_TRANSP, 0);
        lv_obj_add_event_cb(bp_keytgt, bp_back_cb, LV_EVENT_SHORT_CLICKED, NULL);
    }
    lv_label_set_text(bp_note, "POWER OFF\nhold a button to start");
    lv_scr_load(bp_screen); kp_set_one(bp_keytgt);
}
#endif
