# Hypotheses log

Every explanation we act on starts here as a hypothesis. Keep rejected ones: they save the
next person from chasing them again. Newest incident first.

Status: **open** (not yet tested), **supported** (evidence agrees, not proven),
**confirmed** (measured), **rejected** (evidence contradicts).

## 2026-12-15: can the E87 really power off and turn back on with a button?

Question: the custom firmware has no power-off, only a screen-off sleep with the CPU running.
Code reading only; nothing was built or tried on hardware.

| Hypothesis | Status | Evidence / how to test |
|---|---|---|
| The stock firmware had a software power-off with button wake | open | The stock E87 dump contains "Shutdown" and "Do you want to shut it off?", but the string table may be shared between products. The pinned SDK registers PB7, the line of both buttons, as a falling-edge wakeup source (`key_wakeup.c`). |
| After soft power-off a button press does start the chip, but the panel stays dark because its state was not reset | open | Upstream reports that a button did not boot the badge after `power_set_soft_poweroff()`. After the PMU 8 s reset on this unit a press lit the backlight with no image, so some code was running. Test only with the owner's approval and a second wake source (timer), so a failed button wake does not strand the badge. |

## 2026-12-14: the 8 s button-hold reset leaves the badge unbootable

Symptom (feat/swami, swami-v7, hardware): the Settings -> Update screen stopped advertising and froze.
Holding a button for 8-10 s turned the screen off. After that a short press (or plugging in USB)
lit the backlight, but the screen stayed blank and the badge did not advertise in SWAMI.
A second hold changed nothing. Only disconnecting the battery restored a normal boot to the menu.

| Hypothesis | Status | Evidence / how to test |
|---|---|---|
| The PINR long-press acts as a PMU power-off/reset that does not reset the LCD panel or the PMU state the boot relies on, so the next power-on stalls before the UI | open | Backlight without image and no BLE fit an early-boot stall. A battery disconnect, a full power cycle, cleared it. Not measured. |
| The button-hold reset helps recover from hangs | rejected on this unit | It turned a hung badge into one that does not boot; recovery still needed a battery disconnect. |

## 2026-12-04: OTA from macOS takes ~55 min (0.47 s per 168-byte chunk)

| Hypothesis | Status | Evidence / how to test |
|---|---|---|
| The connection's peripheral latency (30 at 15 ms, from `connection_param_table`) lets the badge skip up to ~465 ms of events, so every chunk round trip waits for the badge to wake | confirmed | 0.47 s/chunk matches 31 x 15 ms. The SDK's own RCSP updater calls `notify_update_connect_parameter(3)` (15 ms, latency 0) when a transfer starts; `feat/swami` does the same on `REQ_UPDATE`. Measured 2026-12-14 on hardware, same 1054 KB image, 168-byte chunks from macOS: from the old Update screen 4347 s (0.2 KB/s); from the `feat/swami` Update screen 543 s (1.9 KB/s), 8x faster. |
| macOS cannot use the fragmented write-without-response mode | open | Fragmented 1024-byte chunks: the first chunk was never acknowledged (twice). 336-byte chunks worked but took ~2 s each. Retest after the latency change. |

## 2026-11-09: hang after waking on USB

Symptom: badge suspended with Button 1 while charging at 100%, woken with Button 2. Screen
stayed black, then showed the wallpaper and later the menu, but the UI updated only every
few tens of seconds, ignored touch and almost all key presses, and the badge got warm.
Unplugging USB did not help; holding both buttons for 15 s did not reset it. It stayed in
that state until the battery was completely drained (about 3.5 h); after charging it booted
normally. This confirms the last-resort recovery for a hang on this unit: drain fully, then
charge for a cold boot. Firmware: `dev` before the resource catalogue.

| Hypothesis | Status | Evidence / how to test |
|---|---|---|
| Floating panel TE pin causes an interrupt storm while the panel is off: `lcd_drv_power_off()` sets PC00 to `PORT_HIGHZ` but its falling-edge IRQ stays armed (SDK `lcd_drive.c`) | open | Code reading only. Guard and counter added in `badge_safety.h`; after a suspend, `qix_ble.safety` `last_sleep.te_per_second` near 0 with the guard. An overnight lock drain much lower than the earlier 100% → 11% would support it. |
| Display or touch re-init failed at wake, leaving every frame flush waiting on the panel | open | Fits black-then-image and slowness that survived unplugging; not measured. The TE counter and the UI watchdog give evidence and a way out next time. |
| Radio on USB browns the board out (upstream's reason for the charge screen) | open | Documented upstream; the system overlay removed that protection. Test: drained battery, USB, Scanner/Display open 10-15 min. |
| BLE stack hogging the CPU | rejected | BLE is off in the menu; "BLUETOOTH LOCKED" only refuses to turn it on and changes no radio state. |
| Touch I2C bit-banging starves the UI | rejected as sole cause | Reads are bounded (200 µs clock-stretch cap), worst case ~15 ms of every 20 ms poll; cannot stop the UI by itself. |
| ADKEY scan blocks on a PMU ADC conversion in timer context | rejected | E87 path uses `adc_get_value()`, which reads the sampling queue (SDK `gpadc.h`), not a blocking conversion. |
| Charge-screen loop spinning | rejected | That loop is removed by `prepare-badge-system.py`. |
| `fix/lock-power` clock release saves power | rejected | `lcd_sleep_ctrl()` already releases and re-takes the `ui_show` clock lock; the extra calls were removed. |
