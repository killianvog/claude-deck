# Agents deck — instructions for Claude Code agents

A 4" touchscreen on the user's desk shows the state of their Claude Code agents. The screen is a
**Waveshare ESP32-S3-Touch-LCD-4 V4.0** connected to the MacBook over **USB-C** or
**Bluetooth LE** (battery). No Wi-Fi.

```
Claude Code hooks -> bridge/deckd.py (Mac, http://127.0.0.1:7777) -> USB serial or BLE -> ESP32 firmware
```
USB wins whenever the board is plugged in; deckd only uses Bluetooth while no USB port exists.
Flashing, `hw log`, `snap` and `deck logs` need USB (the firmware sends logs and SNAP lines on
serial only). State, ping/hello and real card taps work on both. `tap` (simulated touch) is
USB only: BLE has no pairing, so anyone in range could otherwise tap ALLOW on a prompt.

You do the coding, building, flashing and testing yourself. The user should only need to look
at the screen or touch it when you ask them to.

## Project facts

- Names: working name claude-deck, public name Rook (was Varde), folder `claude-deck`, repo `killianvog/claude-deck`.
- Roadmap: none yet.
- Commit/push: only when Killian says so.

## Working alongside other agents
The user may run **several agents at once** (for example in Orca, one git worktree per agent),
all sharing **one physical board** and **one bridge**. So:
- Anything that touches the board goes through `tools/hw` or `tools/deck`. Both take the same
  per-port lock (`/tmp/hw-locks/<port>.lock`), so you wait your turn instead of corrupting
  another agent's upload. If you see "board busy, waiting...", that's another worktree; let it finish.
- Never run `pio run -t upload`, `pio device monitor`, `screen` or `minicom` directly. They
  skip the lock, fight the bridge for the serial port, and the monitors never return.
- The board shows whatever was flashed last, from any worktree. Snap right after your own
  flash, and don't assume the running build is yours: check the `fw` build number.
- The bridge runs under **launchd** (`tools/deck bridge install`, done once by the user): it starts
  at login from the **main checkout** and restarts itself if it dies. `tools/deck bridge restart`
  always brings back that main-checkout copy, even from a worktree. To try your own `bridge/`
  changes, run `tools/deck bridge stop`, then `DECK_BRIDGE_LOCAL=1 tools/deck bridge start`.
  When done, `tools/deck bridge restart` to hand it back. Tell the user whenever you do this,
  since it affects their live screen and the other agents.
- Never run `tools/deck bridge install` or `uninstall` yourself: they change what starts at login.
- Pinned fixtures are shared too. Always `tools/deck fixture off` when you're done.

## Toolchain rules
- Use **PlatformIO only** (`firmware/platformio.ini`). Never give Arduino IDE instructions.
- If the **`platformio-hardware` skill** is installed, follow it for the hardware loop and crash
  triage. This file wins where they disagree. `tools/hw` (from that skill) ships in this repo.
- Versions are pinned to Waveshare's **V4.0 CI** (github.com/waveshareteam/ESP32-S3-Touch-LCD-4,
  branch `main`, commit aa604c1): Arduino-ESP32 **3.3.11** (pioarduino platform `55.03.311`),
  partition `app3M_fat9M_16MB`, **LVGL 8.4.0** (not 9, the v9 API is different),
  SensorLib 0.2.6. Ask before bumping any of these.
- Two libraries are vendored in `firmware/lib/` (each has a `VENDORED.md` with source and why):
  - `WS_CH32_IO` 0.1.0: Waveshare-only driver for the V4 CH32V003 helper.
  - `GFX_Library_for_Arduino` 1.5.3: Waveshare's copy with a small patch so it compiles on
    core 3.3. Upstream 1.5.3 from the registry fails to build.
- `pio` is either on PATH or at `~/.platformio/penv/bin/pio`. Both tools find it either way.

## The loop
Two tools. `tools/hw` is the generic one from the skill (build, flash, serial, crashes).
`tools/deck` is this project's (bridge, screen, touch, fixtures, preview). `tools/hw`
defaults `HW_BRIDGE=http://127.0.0.1:7777`, so it pauses the bridge while it owns the port.

| step | command | notes |
|---|---|---|
| compile | `tools/hw build` | must pass before you say you're done |
| look at the UI without hardware | `tools/deck preview [fixture]` | renders the real `ui.cpp` with LVGL on the Mac, prints PNG paths. **Read the PNGs to check your work.** Use this for every UI change. |
| flash the board | `tools/deck flash` | runs `tools/hw flash` (lock, bridge pause, upload, 8 s boot log), then waits for the new firmware's `hello` |
| boot / crash output | `tools/hw log 15 --reset` | bounded serial capture, decodes backtraces. Add `--until REGEX` to stop early. `tools/deck monitor N` is the same thing |
| pasted crash | `tools/hw decode crash.txt` | addr2line against the last build |
| see the real screen | `tools/deck snap` | screenshot from the device framebuffer, prints a PNG path |
| simulate a touch | `tools/deck tap X Y` | 0–479, origin top-left, same coordinates as the PNGs. USB only |
| show test data | `tools/deck fixture busy` / `tools/deck fixture off` | pins a fake state from `tools/fixtures/*.json` |
| device output | `tools/deck logs 100` | `Serial.printf` output, kept by the bridge |
| bridge | `tools/deck bridge start\|restart\|status\|log` | runs under launchd, see "Working alongside other agents" |

`tools/hw erase` wipes all flash and refuses without a flag: ask the user first.

## Code map
- `firmware/src/board.cpp`: CH32V003 helper, display (ST7701 RGB panel via Arduino_GFX), GT911
  touch, LVGL glue, tap injection, framebuffer dump. Pins, timings and init order are copied
  from Waveshare's **V4.0** `09_LVGL_Widgets` example (cited in the comments). Don't change
  them without a reason.
- `firmware/src/protocol.cpp|h`: the JSON-lines protocol (documented in `protocol.h`), read from
  both USB serial and BLE.
- `firmware/src/ble_link.cpp|h`: BLE peripheral "Claude Deck", Nordic UART Service (UUIDs also
  in `deckd.py`). No pairing/bonding, so NimBLE never writes flash.
- `firmware/src/ui.cpp|h`: rendering only. Everything LVGL runs in `loop()`, so there are no locks.
  3 x 2 grid of agent cards, each with a robot.
- `firmware/src/robot.cpp|h`: procedural pixel robots, seeded by a hash of the session name. It was
  designed in a browser playground first; `robot.cpp` is now the source of truth.
- `firmware/src/fonts/brand_*.c`, `brand_fonts.h`: the UI fonts, all JetBrains Mono (Bold for
  titles, names, buttons and labels, Regular for body text), 4 bpp, ASCII only. Generated by
  `tools/brandfonts.sh` from the .ttf files (not in the repo); never edit the .c by hand. The font
  is OFL: keep `firmware/src/fonts/OFL.txt` next to the bitmaps. Four screen themes (`ui_set_theme()`, build flag `DECK_THEME`, graphite by default;
  the simulator reads the `DECK_THEME` env var); orange means only "needs you" in every theme. `px_fonts.c` and
  `tools/pixelfont.py` are the old pixel fonts, no longer used by the UI.
- `firmware/include/lv_conf.h`: Waveshare's config with `LV_TICK_CUSTOM 1`, `LV_MEM_SIZE` 128 KB
  (allocated in PSRAM on the device) and demos off. Montserrat 8–48 are enabled.
- `firmware/lib/`: vendored libraries, see above.
- `firmware/sim/`: desktop simulator used by `tools/deck preview` (compiles ui.cpp + protocol.cpp
  against the LVGL that PlatformIO downloaded). Keep `ui.cpp` free of hardware calls so it
  keeps compiling there. Put hardware code in `board.cpp`.
- `bridge/deckd.py`: hook receiver, session tracking (names are `repo/branch` for Orca
  worktrees), serial and BLE links, and the HTTP API used by both tools (`/release` and `/resume`
  let `tools/hw` take the port). Needs pyserial + bleak from `bridge/.venv` (`tools/deck bridge
  deps`); deckd re-runs itself with that venv's python, so the launchd plist didn't change.
- `bridge/install_hooks.py`: adds or removes the hooks in `~/.claude/settings.json`. Only
  run it when the user asks.
- `tools/hw`: from the `platformio-hardware` skill, with the bridge default added.
- `tools/fixtures/*.json`: test states `{"s":[{"id","n","st":"need|work|idle|done","d"}]}`.
  `page-*.json` add `"det"` (the agent page's data) and `"_open":"<id>"`, which makes `preview`
  show that agent's page. On the board: pin the fixture, then `tools/deck send '{"t":"open","id":"<id>"}'`.
- **Orca is optional.** Without its CLI (or with `DECK_NO_ORCA=1`), deckd is watch-only: prompts
  arrive as k = "mac" ("answer on the Mac"), no replies are generated, and det carries `"ro":1`
  so the deck greys out INTERRUPT. "Open on Mac" then activates `DECK_TERMINAL` (default
  Terminal). Fixture: `page-noorca`.
- Agent page buttons go through Orca's CLI: "open on Mac" = `orca terminal switch`, interrupt =
  Esc sent with `orca terminal send`. The hooks pass each agent's `ORCA_TERMINAL_HANDLE` as the
  `X-Orca-Terminal` header; without it deckd uses the only Claude terminal in that worktree.
- Answer buttons: the `PermissionRequest` hook (watch-only, it never answers) gives deckd the
  prompt; the page shows ALLOW / DENY, or one button per option of a single single-select
  question (anything else: "answer on the Mac"). deckd types "1" (always Yes), Esc (No: its number
  moves with the menu) or the option's digit, but only after `orca terminal read --screen` shows
  the menu is still up, since a prompt cancelled on the Mac fires no hook. Keys verified on
  Claude Code 2.1.312.
- Reply buttons: opening a finished agent's page makes deckd ask Haiku (`claude -p`, hooks off so
  it never shows on the deck) for what the agent said plus up to 3 replies, cached until its next
  hook event. They ride in det's "ask" with k = "reply" and use the same `answer` command; the
  deck needs two taps within 3 s. deckd types the reply + Enter only when both Orca's composer
  (`draft` in `orca terminal read`) and Claude's input box are empty; the grey `Try "..."`
  placeholder counts as empty.
  `tools/deck replies off` turns them off (`~/.config/claude-deck/config.json`, read live).
- Claude's 60 s "waiting for your input" Notification (`notification_type: idle_prompt`) is
  ignored: a finished agent stays "done" (no "needs you", no screen wake, replies stay up).
  Never test interrupt or answers on a real agent's terminal: make a throwaway one with `orca terminal create`.
  Add a fixture for each new UI state you build.

## Definition of done for firmware/UI changes
1. `tools/hw build` passes with no new warnings in `src/`.
2. `tools/deck preview` PNGs look right. Check text overflow, alignment and every state.
3. `tools/deck flash`, then `tools/deck snap` matches the preview. For touch features, use `tools/deck tap`
   and check `tools/deck logs`.
4. Ask the user to check anything a screenshot can't prove (real finger touch, brightness,
   animation smoothness, battery).

## Gotchas
- **V4 has a CH32V003 helper MCU at I2C 0x24** (V3 had a TCA9554 expander). It drives LCD
  reset, touch reset, SYS_EN, backlight, buzzer and the battery ADC, so it must start before
  the display and touch. If the screen is blank *and* touch is missing, look for
  `[board] CH32V003 NOT FOUND` in the boot log before touching display code: a dead shared I2C
  bus (SDA 15 / SCL 7) looks like several unrelated failures.
- **Buzzer:** an on/off buzzer on the CH32's output bit 6 (BEE_EN), one pitch, no volume. It
  shares REG_OUTPUT with SYS_EN, so `board.cpp` always writes the full known value: a stray write
  there powers the board off on battery. An agent that newly needs you plays two 15 ms ticks
  (picked by ear). A short PWRKEY press toggles mute, saved in NVS. `tools/deck send
  '{"t":"beep","n":2,"on":15,"off":90}'` plays one, so fixtures with "need" agents tick too.
- **Power:** PWRKEY switches the battery on in hardware and reads on **GPIO16** (low = pressed,
  found by probing; not in the vendor docs). `board_poll()` turns a 2 s hold into "off": the CH32
  drops SYS_EN, and on USB (where the board can't die) it deep-sleeps until the next press. The
  vendor init drops SYS_EN for 200 ms, which can kill a battery boot, so `ch32_init()` in
  `board.cpp` replaces it. Booted from USB with the battery not switched on, unplugging USB
  turns the board off: that's the hardware, not a bug.
- Battery: `board_battery_volts()` reads ~4.27 V with no battery (charger output). A full charge
  ran 8.7 h (2026-10-29, 4.12 V -> cell protection at ~2.9 V, ~345 mA average, no Wi-Fi).
  `battery_poll()` switches off below 3.4 V (3 readings in a row, the ADC wobbles ~50 mV).
- **Flash writes shift the screen:** any FAT/NVS write at runtime stalls PSRAM, and the RGB panel
  slides down and wraps (verified 2026-10-28; `esp_lcd_rgb_panel_restart()` didn't help). Don't
  write flash in normal use (the runtime test's flash log was removed for this): `WiFi.persistent(false)`, no settings saves. The real fix would be
  a custom sdkconfig (`SPIRAM_XIP_FROM_PSRAM`); not done, no OTA planned.
- If upload says "No serial data received", ask the user to hold BOOT and tap RESET, flash, then
  tap RESET again (nothing may press BOOT, or it reboots into download mode).
- **Backlight** = CH32 PWM register 0x05, **inverted**: 0 = full brightness (boot value), 255 = off.
  `board_set_backlight()`; test with `tools/deck send '{"t":"bl","v":N}'`. The UI sleeps after 3 min
  untouched (dims at 2:30): backlight off, animations stop, link stays up. Waking touch is eaten
  by a shield object; an agent that newly needs you wakes it. `[ui] screen asleep` in `deck logs`.
- GT911 touch answers on 0x5D or 0x14. `board.cpp` probes both, like the vendor example.
- Online docs and examples for "ESP32-S3-Touch-LCD-4" often describe V3. Check the revision
  before copying anything; the vendor's `V3.0` branch is the old board.
- The fonts are ASCII only. The bridge strips non-ASCII before sending.
- The panel is mounted rotated (`PANEL_ROTATION 2`). `snap` un-rotates it. If a snap ever
  looks upside down compared with the real screen, ask the user before "fixing" it.
- On native USB, the port can disappear for a second after flashing or a reset. The bridge
  and `tools/hw` reconnect by themselves.
- **The bridge only holds the deck's port**, so other boards on the Mac can still be flashed. It
  pings Espressif native-USB ports (VID 0x303A) for up to 5 s, keeps one that answers `hello` and
  remembers its USB serial number in `~/.config/claude-deck/decks.json`. A board that stays silent
  is left alone until the bridge restarts or gets a `/resume` (`tools/hw` sends one after
  flashing, so a freshly flashed deck is found). `DECK_PORT` skips all of this.
- **Internal RAM is tight.** The RGB panel's bounce buffers need internal DMA RAM, so `ble_begin()`
  runs right after `gfx->begin()`, and LVGL's 128 KB pool lives in PSRAM (`LV_MEM_POOL_ALLOC` in
  `lv_conf.h`). Starting BLE before the display boot-looped with "no mem for bounce buffer";
  with the pool internal, BLE failed with "hci inits failed". About 119 KB stays free after BLE.
- A crash in `setup()` restarts too fast for esptool's auto-reset ("No serial data received"):
  ask the user for BOOT + RESET (see above). If the Mac sees no USB port at all, ask them to replug.
- The radio writes its calibration to flash on its very first boot (stored after the first boot). After `tools/hw erase`, expect the screen to shift once on the next boot; reboot fixes it.
- Bluetooth is the wireless transport (chosen over Wi-Fi: no router needed).
  macOS didn't ask for a Bluetooth permission, from the terminal or under launchd.
