# Hypotheses log

Every explanation we act on starts here as a hypothesis. Keep rejected ones: they save the
next person from chasing them again. Newest incident first.

Status: **open** (not yet tested), **supported** (evidence agrees, not proven),
**confirmed** (measured), **rejected** (evidence contradicts).

## 2026-12-16: battery almost empty after one night with the screen off

Symptom (feat/swami, swami-v8, hardware, owner's report): screen off overnight, battery nearly
empty in the morning. The start level was not recorded. That build had no `badge_safety.h`.

| Hypothesis | Status | Evidence / how to test |
|---|---|---|
| TE pin interrupt storm while the panel is off (see 2026-11-09) | open | The guard was missing from feat/swami; swami-v10 adds it. Test: suspend for an hour or overnight, note the battery before and after, then read `last_sleep` with `python -m qix_ble.safety ADDRESS`. |
| The CPU never enters a low-power mode in our sleep (`TCFG_LOWPOWER_LOWPOWER_SEL 0`, 30 ms poll), so some drain remains even without a storm | open | Code reading only. Compare the drain after the guard. Modes 1/2 are untested on this board and need the owner's approval. |
| The TE guard alone fixes the drain | open, doubtful | swami-v10, 2026-12-16: owner reports about 15% in roughly 1.5 h, screen state not confirmed, TE counter not read. |
| The badge was left awake | open | There was no inactivity timeout. swami-v10 sleeps after 5 min without touch, keys or a new card (never on the Update screen). |

Power-off control: left out of swami-v10 because no wake source is proven. Added to swami-v12
as an experiment; the owner accepts disconnecting the battery if it does not start again.

| Hypothesis | Status | Evidence / how to test |
|---|---|---|
| `check_power_on_key()` (AD < 10, our buttons read 279-737) powers the badge off again after a key wake | rejected for this build | Code reading: `TCFG_AUTO_POWERON_ENABLE 1` returns from `app_poweron_check()` before that check. |
| With the 10K pull-up of `key_wakeup.c` a pressed button is not a valid low on PB7 | open | From the measured AD values the buttons are ~11K, ~22K and ~7K to ground. With 10K that gives about 1.1-2.2 V (vendor docs: avoid 1.3-1.7 V); with 100K about 0.2-0.6 V. `adkey_init()` later selects 100K, so which pull is active in soft-off is not known. |
| Waiting for release and re-arming PB7 as a digital input with 100K lets a button start the badge after soft power-off | open | `badge_poweroff.h` (swami-v12, Settings -> Power off). Test: "Test (3 min)", wait 30 s, hold a button; it must start well before 3 min. If only the RTC alarm starts it, the key wake still fails. |
| The chip wakes but the panel is not re-initialised | open | Same picture as after the PMU reset on 2026-12-14: backlight, no image. |

Result, 2026-12-17 (swami-v12, hardware, owner's report): "Power off" was used without "Test", so no
RTC alarm was armed. Holding a button did not light the screen; the charger and holding both buttons
did not either, and a Mac scan did not see the badge. Reconnecting the battery restored it.
The hold was up to 10 s on our instruction, which can itself trigger the 8 s PMU reset (2026-12-14),
so this does not show whether the chip woke. No backlight was seen, unlike on 2026-12-14.
In practice the 100K re-arm did not give a usable button start. The control was removed after v12.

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
