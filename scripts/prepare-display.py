#!/usr/bin/env python3
"""Apply the display overlay after setup-badge-build.sh, without editing upstream's patch.

Only expected, exact SDK snippets are changed; repeat runs are no-ops. No device I/O.
"""
from pathlib import Path
import argparse
import hashlib
import json
import sys

ROOT = Path(__file__).resolve().parents[1]
SDK = ROOT / "tools/community-re/jieli-sdks/e_badge_707_sdk_200"
UI = "SDK/apps/common/ui/lvgl_v8/lvgl_main.c"
QIX = "SDK/apps/common/third_party_profile/jieli/rcsp/qix_ota_server.c"
MARK = "/* BADGE_DISPLAY_OVERLAY_V1 */"
MANIFEST = ".badge-display-overlay.json"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def check(sdk, allow_headers=False):
    record = json.loads((sdk / MANIFEST).read_text(encoding="utf8"))
    system_path = sdk / ".badge-system-overlay.json"
    system = json.loads(system_path.read_text(encoding="utf8")) if system_path.exists() else None
    if record["base_patch_sha256"] != digest((ROOT / "patches/badge/badge-menu.patch").read_bytes()):
        raise ValueError("Upstream patch changed; re-create the SDK before applying this overlay")
    for name, expected in record["files"].items():
        if system and name in system["files"]:
            if system["base_files"].get(name) != expected:
                raise ValueError("System overlay does not match this Display base")
            expected = system["files"][name]
        if allow_headers and name.endswith(".h"):
            continue
        if digest((sdk / name).read_bytes()) != expected:
            raise ValueError(f"SDK display source changed outside the overlay: {name}")
        if name.endswith(".h") and digest((ROOT / "firmware/display" / Path(name).name).read_bytes()) != expected:
            raise ValueError("Display header changed; rerun scripts/prepare-display.py")
    return record


def replace(text, old, new, count=1):
    found = text.count(old)
    if found != count:
        raise ValueError(f"Expected {count} occurrences, found {found}: {old[:80]!r}")
    return text.replace(old, new)


ADKEY_SCAN = "SDK/apps/common/device/key/adkey.c"
CHORD_MARK = "/* SWAMI: two-button restart */"
CHORD_ANCHOR = "    u8 need    = pb7_low ? BADGE_ADKEY_PRESS_DEBOUNCE_FAST : BADGE_ADKEY_PRESS_DEBOUNCE;\n"
CHORD_CODE = CHORD_ANCHOR + """    """ + CHORD_MARK + """
    /* Hold BOTH buttons for 5 s -> cpu_reset(), a normal software chip reset (owner-approved,
     * after guilhem/jieli-ble-badge PR #5). Runs here, in the key-scan timer, so it works while
     * the UI task is stuck. The stock PMU 8 s pin reset stays off: on hardware it left the badge
     * unbootable until the battery was disconnected (docs/hypotheses.md, 2026-12-14).
     * Needs a full release after boot first, and never fires while a BLE upload is writing
     * flash (g_badge_update_active: firmware OTA or raw/resource writes). */
    {
        static u16 chord_scans;
        static u8 chord_armed, chord_gap;
#ifdef CONFIG_BADGE_MENU
        extern volatile u8 g_badge_update_active;
        u8 busy = g_badge_update_active;
#else
        u8 busy = 0;
#endif
        u8 both = pb7_low && ad_data > 8 && ad_data <= __this->ad_value[0] && __this->key_value[0] == KEY_AD_NUM2;
        /* Hardware check 2026-12-14: 5 s did not fire, 10 s did once, then not again. The
         * contacts bounce while both are held (the AD jumps above the "both" level) and the
         * presses are rarely simultaneous, so a strict count kept restarting. Now: the count
         * starts at the first "both" sample, keeps running through bounces up to 0.5 s, and
         * restarts only after 0.5 s without "both". */
        if (!pb7_low && ad_data >= 3600) {
            chord_armed = 1;
            chord_scans = 0;
            chord_gap = 0;
        } else if (busy || !chord_armed) {
            chord_scans = 0;
            chord_gap = 0;
        } else if (both || chord_scans) {
            if (both) {
                chord_gap = 0;
            } else if (++chord_gap > 50) {   /* 0.5 s without "both": start over */
                chord_scans = 0;
                chord_gap = 0;
            }
            if ((both || chord_scans) && ++chord_scans >= 500) {   /* 5 s at 10 ms per scan */
                extern void cpu_reset(void);
                chord_armed = 0;
                cpu_reset();
            }
        }
    }
"""


def enable_two_button_reset(sdk):
    """Both buttons held 5 s -> software chip reset from the key scan (not the PMU pin reset)."""
    path = sdk / ADKEY_SCAN
    if not path.exists():  # unit-test fixtures carry only the UI files
        return
    text = path.read_text(encoding="utf8")
    if CHORD_MARK in text:
        return
    path.write_text(replace(text, CHORD_ANCHOR, CHORD_CODE), encoding="utf8", newline="\n")
    print("Two-button restart (5 s) enabled")


def prepare(sdk):
    enable_two_button_reset(sdk)
    ui = (sdk / UI).read_text(encoding="utf8")
    qix = (sdk / QIX).read_text(encoding="utf8")
    if (MARK in ui) != (MARK in qix):
        raise ValueError("Partial overlay detected; restore the two SDK files before retrying")
    if MARK in ui:
        if (sdk / ".badge-system-overlay.json").exists():
            check(sdk)
            print("Display overlay verified; system overlay is installed")
            return
        check(sdk, allow_headers=True)
        refresh_headers(sdk)
        print("Display overlay already applied; headers refreshed")
        return
    ui = replace(ui, "static lv_obj_t *g_menu_btns[4];", "static lv_obj_t *g_menu_btns[5];")
    ui = replace(ui, "volatile u8 g_badge_mouse_mode;", "volatile u8 g_badge_mouse_mode;\nextern volatile u8 g_badge_display_mode;")
    ui = replace(ui, "    g_ble_want_on = 0;\n    ble_module_enable(0);",
                 "    g_ble_want_on = 0;\n    g_badge_display_mode = 0; /* includes USB/charge exits */\n    ble_module_enable(0);")
    ui = replace(ui, "static void badge_menu_build(void)\n{", MARK + '\n#include "badge_display_ui.h"\n#include "badge_poweroff.h"\n\nstatic void badge_menu_build(void)\n{')
    ui = replace(ui, "static const char *const items[4]", "static const char *const items[5]")
    ui = replace(ui, '"Bluetooth Spoofing", "Bluetooth Mouse", "Bluetooth Scanner", "Settings"',
                 '"Bluetooth Spoofing", "Bluetooth Mouse", "Bluetooth Scanner", "Settings", "SWAMI"')
    ui = replace(ui, "for (int i = 0; i < 4; i++) {\n        if (g_menu_btns[i])", "for (int i = 0; i < 5; i++) {\n        if (g_menu_btns[i])")
    # Menu: only SWAMI and Settings; Spoofing, Mouse and Scanner stay in the code but get no button.
    ui = replace(ui, "for (int i = 0; i < 4; i++) {\n        lv_obj_t *btn = g_menu_btns[i]",
                 "for (int i = 0; i < 5; i++) {\n        if (i < 3) { g_menu_btns[i] = NULL; continue; }\n        lv_obj_t *btn = g_menu_btns[i]")
    ui = replace(ui, "0, 70 + i * 68);", "0, i == 4 ? 110 : 190);")
    ui = replace(ui, "i == 1 ? mouse_open_cb : (i == 2 ? scanner_open_cb : (i == 3 ? settings_open_cb : spoof_open_cb))",
                 "i == 4 ? display_open_cb : (i == 1 ? mouse_open_cb : (i == 2 ? scanner_open_cb : (i == 3 ? settings_open_cb : spoof_open_cb)))")
    ui = replace(ui, "            lv_timer_handler();\n            os_time_dly(1);",
                 "            badge_display_tick();\n            lv_timer_handler();\n            os_time_dly(1);")
    ui = replace(ui, 'lv_label_set_text(title, "BADGE TOOL");', 'lv_label_set_text(title, "");   /* SWAMI: no menu title */')
    ui = replace(ui, 'lv_label_set_text(li, "e-badge\\n\\nButton 2 or swipe: open\\nButton 1: suspend");',
                 'lv_label_set_text(li, "SWAMI Remote");   /* SWAMI: lock screen without a wallpaper */')
    # SWAMI: Button 2 sends a "button" event (touch kind 3) to the host, which confirms the number.
    ui = replace(ui, """                    } else if (act == g_menu_scr) {
                        if (edge == KEY_AD_NUM0)      { badge_lock_show(); acted = 1; }             /* back  -> lock */
                    }""", """                    } else if (act == g_menu_scr) {
                        if (edge == KEY_AD_NUM0)      { badge_lock_show(); acted = 1; }             /* back  -> lock */
                    } else if (act == bd_screen && g_badge_display_mode) {
                        if (edge == KEY_AD_NUM1)      { bd_touch_send(3, bd_touch_last); acted = 1; } /* SWAMI: confirm */
                    }""")
    # SWAMI buttons: asleep, Button 2 wakes straight into SWAMI; in SWAMI, Button 1 = sleep.
    ui = replace(ui, """                if (g_badge_adkey_kv != NO_KEY) {
                    badge_lock_wake();
                    while (g_badge_adkey_kv != NO_KEY) { os_time_dly(2); }  /* wait for release */
                }""", """                if (g_badge_adkey_kv != NO_KEY) {
                    u8 wake_kv = g_badge_adkey_kv;   /* SWAMI: Button 2 wakes straight into SWAMI */
                    u32 wake_t0 = timer_get_ms();
                    /* Wake only on a hold, so a press in a pocket or bag does nothing. */
                    while (g_badge_adkey_kv != NO_KEY && (u32)(timer_get_ms() - wake_t0) < BD_WAKE_HOLD_MS) {
                        wake_kv = g_badge_adkey_kv;
                        os_time_dly(2);
                    }
                    if (g_badge_adkey_kv == NO_KEY) { continue; }   /* released early: stay asleep */
                    badge_lock_wake();
                    while (g_badge_adkey_kv != NO_KEY) { os_time_dly(2); }  /* wait for release */
                    if (wake_kv == KEY_AD_NUM1) { display_open_cb(NULL); }
                }""")
    ui = replace(ui, "            /* Not suspended: edge-detect the two hardware buttons for lock control.",
                 """            {   /* Auto-sleep after 5 min of inactivity (bd_auto_sleep) */
                int idle = bd_auto_sleep(lv_disp_get_inactive_time(NULL), g_badge_adkey_kv != NO_KEY,
                                         g_on_update_scr, g_badge_update_active);
                if (idle < 0) {
                    lv_disp_trig_activity(NULL);
                } else if (idle) {
                    if (g_badge_display_mode) { display_back_cb(NULL); }   /* SWAMI: radio off too */
                    bd_sleep_req = 1;
                }
            }
            if (bp_request) {     /* Settings -> Power off; does not return when it works */
                u8 kind = bp_request;
                bp_request = 0;
                badge_power_off(kind);
            }
            if (bd_sleep_req) {   /* SWAMI: Button 1 = sleep (LCD ops belong to this loop, not a callback) */
                bd_sleep_req = 0;
                while (g_badge_adkey_kv != NO_KEY) { os_time_dly(2); }
                badge_lock_enter();
                continue;
            }
            /* Not suspended: edge-detect the two hardware buttons for lock control.""")
    # Settings: "Power off" between Brightness and Back (experimental, owner-approved).
    ui = replace(ui, "static lv_obj_t *g_settings_btns[3];", "static lv_obj_t *g_settings_btns[4];")
    ui = replace(ui, "    lv_group_add_obj(g_kp_group, g_settings_btns[2]);\n",
                 "    lv_group_add_obj(g_kp_group, g_settings_btns[3]);\n    lv_group_add_obj(g_kp_group, g_settings_btns[2]);\n")
    ui = replace(ui, "lv_obj_align(up, LV_ALIGN_TOP_MID, 0, 110);", "lv_obj_align(up, LV_ALIGN_TOP_MID, 0, 66);")
    ui = replace(ui, "lv_obj_align(br, LV_ALIGN_TOP_MID, 0, 185);", "lv_obj_align(br, LV_ALIGN_TOP_MID, 0, 134);")
    ui = replace(ui, "        lv_obj_t *sb = g_settings_btns[2] = lv_btn_create(g_settings_scr);\n",
                 """        lv_obj_t *po = g_settings_btns[3] = lv_btn_create(g_settings_scr);
        lv_obj_set_size(po, 260, 60);
        lv_obj_align(po, LV_ALIGN_TOP_MID, 0, 202);
        lv_obj_add_event_cb(po, bp_open_cb, LV_EVENT_SHORT_CLICKED, NULL);
        lv_obj_t *pol = lv_label_create(po);
        lv_label_set_text(pol, "Power off");
        lv_obj_center(pol);
        lv_obj_t *sb = g_settings_btns[2] = lv_btn_create(g_settings_scr);
""")
    # A wake starts a fresh auto-sleep countdown: the idle time grew during the sleep.
    ui = replace(ui, "    g_badge_locked = 0;           /* the main loop resumes -> renders the lock image */\n",
                 "    g_badge_locked = 0;           /* the main loop resumes -> renders the lock image */\n"
                 "    lv_disp_trig_activity(NULL);  /* restart the auto-sleep countdown */\n")
    needle = "static void qix_handle_frame(u8 cmd, const u8 *p, u16 plen)\n{\n#ifdef CONFIG_BADGE_MENU"
    qix = replace(qix, needle, """static void qix_handle_frame(u8 cmd, const u8 *p, u16 plen)
{
#ifdef CONFIG_BADGE_MENU
    /* BADGE_DISPLAY_OVERLAY_V1 */
    /* Display accepts only its own RAM-only protocol.
     * OTA and raw flash remain accessible exclusively through the Update screen. */
    extern volatile u8 g_badge_display_mode;
    extern int badge_display_command(u8 cmd, const u8 *p, u16 plen);
    if (g_badge_display_mode) {
        badge_display_command(cmd, p, plen);
        return;
    }
    if (cmd == 0x90) { badge_display_command(cmd, p, plen); return; }""")
    # Fast OTA (owner-approved): like the SDK's own RCSP updater (rcsp_ch_loader_download.c),
    # ask for 15 ms / latency 0 when an update starts. The default latency 30 let the badge
    # skip up to ~465 ms of connection events per chunk (hypothesis from the 0.47 s/chunk rate).
    qix = replace(qix, "        qix_ota_total  = p[13] | (p[14] << 8) | (p[15] << 16) | ((u32)p[16] << 24);\n        qix_ota_offset = 0;\n",
                  "        qix_ota_total  = p[13] | (p[14] << 8) | (p[15] << 16) | ((u32)p[16] << 24);\n        qix_ota_offset = 0;\n"
                  "        { extern void notify_update_connect_parameter(u8 table_index); notify_update_connect_parameter(3); } /* fast OTA: 15 ms, latency 0 */\n"
                  "        { extern volatile u8 g_badge_update_active; g_badge_update_active = 1; } /* upload running: no two-button restart; cleared on disconnect */\n")
    # qix_send_frame is private; expose only the dedicated response opcode.
    qix += """
#ifdef CONFIG_BADGE_MENU
void badge_display_reply(const u8 *data, u16 len)
{
    qix_send_frame(0x91, data, len);
}
#endif
"""
    # Validate every replacement before touching any SDK file.
    for name in ("badge_display_protocol.h", "badge_display_ui.h", "badge_swami_font.h", "badge_poweroff.h"):
        (ROOT / "firmware/display" / name).read_bytes()
    (sdk / UI).write_text(ui, encoding="utf8", newline="\n")
    (sdk / QIX).write_text(qix, encoding="utf8", newline="\n")
    refresh_headers(sdk)
    print("Display overlay applied; build the E87 OTA image next")


def refresh_headers(sdk):
    names = [UI, QIX]
    for name in ("badge_display_protocol.h", "badge_display_ui.h", "badge_swami_font.h", "badge_poweroff.h"):
        target = (sdk / UI).with_name(name)
        target.write_bytes((ROOT / "firmware/display" / name).read_bytes())
        names.append(target.relative_to(sdk).as_posix())
    record = {"base_patch_sha256": digest((ROOT / "patches/badge/badge-menu.patch").read_bytes()),
              "files": {name: digest((sdk / name).read_bytes()) for name in names}}
    (sdk / MANIFEST).write_text(json.dumps(record, indent=2), encoding="utf8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, default=SDK)
    parser.add_argument("--check", action="store_true", help="validate installed overlay without modifying it")
    args = parser.parse_args()
    try:
        check(args.sdk) if args.check else prepare(args.sdk)
    except (OSError, ValueError, KeyError) as error:
        print(f"Display setup failed: {error}", file=sys.stderr)
        sys.exit(1)
