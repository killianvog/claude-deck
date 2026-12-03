# Claude Deck

A 4" touchscreen for your desk that shows what your Claude Code agents are doing. Each agent
gets its own pixel robot. When one needs you, its card turns orange and the deck ticks; tap it to
allow a command, answer a question or send a quick reply without going back to your Mac.

![The deck on a cutting mat, six agents moving on screen](docs/photos/loop.webp)

- **Orange, hopping**: needs you (a permission prompt or a question). Orange means only that.
  **Blue, walking**: working, with the tool it's using. **White tag**: done, your turn.
  **Grey, asleep**: idle.
- **Tap a card** for the agent's page: what it's doing, your last prompt, how long it has been
  thinking, tokens today and this week.
- **Answer from the deck**: ALLOW (blue) / DENY a command, pick an option of Claude's question, or send
  one of three suggested replies when an agent finishes.
- Runs on USB-C, or on a battery over Bluetooth (about 8 hours). Sleeps after 3 minutes untouched.

![The deck with six agents](docs/deck.gif)

| Answer a prompt | Reply to a finished agent |
|---|---|
| ![ALLOW / DENY on the agent page](docs/answer.png) | ![Suggested replies](docs/replies.png) |

## What you need

**Hardware**

| part | notes |
|---|---|
| [Waveshare ESP32-S3-Touch-LCD-4](https://www.waveshare.com/esp32-s3-touch-lcd-4.htm), **V4.0** | the revision is printed on the board. V3 is different inside and won't work |
| USB-C **data** cable | a charge-only cable can't flash |
| LiPo battery, optional | 3.7 V, 8 x 50 x 60 mm ("805060", about 3000 mAh), JST-PH 2.0 plug, with a protection circuit. The author used [this one](https://www.kubii.com/fr/alimentations-protections/4913-batterie-3000mah-li-po-3272496324541.html) |
| 3D-printed case, optional | see [enclosure/](enclosure/), plus 4 x M2.5 x 6 mm screws and some kapton tape |

> **Check the battery plug's polarity before you plug it in.** These batteries don't all wire it
> the same way round, and a reversed plug can damage the board. Red must go to **+** on the
> board's battery header.

| The parts | Battery taped into the case |
|---|---|
| ![Board, battery and printed case laid out](docs/photos/parts.jpg) | ![The battery in the case, the board next to it](docs/photos/battery-in-case.jpg) |

**Software**

- **macOS** (the bridge uses launchd and AppleScript).
- [Claude Code](https://claude.com/claude-code).
- [PlatformIO](https://platformio.org/): `brew install platformio`, or the VS Code extension.
- Python 3.
- [Orca](https://github.com/stablyai/orca), optional. It's only needed for the buttons that type
  into an agent's terminal (answers, replies, interrupt). Without it, the deck shows everything
  and you answer on the Mac.

## Set up (about 10 minutes)

```sh
git clone https://github.com/killianvog/claude-deck.git
cd claude-deck
```

Plug in the board, then:

```sh
tools/deck bridge deps      # Python venv for the bridge (pyserial, bleak)
tools/deck flash            # builds and flashes; the first build downloads the toolchain
tools/deck bridge install   # starts the bridge now and at every login
tools/deck fixture busy     # the screen fills with fake agents: it works
tools/deck fixture off
tools/deck hooks            # connects Claude Code (backs up ~/.claude/settings.json first)
```

Start any Claude Code session: it shows up on the deck as `repo/branch` (or the folder name).
Sessions that were already running appear at their next step.

![Claude Deck next to a MacBook, six agents on screen](docs/photos/desk.jpg)

**Bluetooth**: unplug USB and switch the battery on with the power key. The bridge finds the
deck by itself.

**If flashing fails** with "No serial data received": unplug the USB cable, plug it back in and
run `tools/deck flash` again. If it still fails, hold **BOOT**, tap **RESET**, let go of BOOT,
flash, then tap RESET once more.

## Using it

- **Power key**: tap = sound on/off (remembered). Hold 2 s = off. On USB, holding it puts the
  deck to sleep and a press wakes it.
- **Interrupt** and **suggested replies** need two taps within 3 seconds, so brushing the screen
  can't stop an agent or send a message.
- A reply is only typed when the agent's input box on the Mac is empty. Otherwise the deck says
  why, and you can retry.
- **Open on Mac** brings the agent's terminal to the front.

![Tapping ALLOW on a permission prompt](docs/photos/answer-in-hand.jpg)

## Settings

Stored in `~/.config/claude-deck/config.json` and read live by the bridge.

| setting | what it does |
|---|---|
| `tools/deck replies off` | turns suggested replies off (`on` turns them back on) |
| `"terminal": "iTerm"` (edit the file) | the app **Open on Mac** brings forward (default: Orca if installed, else Terminal) |

The screen theme is a build flag: graphite (dark grey) by default. Add `-DDECK_THEME=0` (paper),
`1` (night) or `2` (blue) to `build_flags` in `firmware/platformio.ini` and flash again.

## Privacy and cost

- Everything stays on your Mac. Claude Code hooks post to the bridge on `127.0.0.1`, and the
  bridge talks to the deck over USB or Bluetooth. No account, no cloud, no Wi-Fi.
- **Suggested replies** send the finished agent's last message to Claude Haiku (through
  `claude -p`, on your own Claude plan), once per page you open. Turn them off with
  `tools/deck replies off`.
- Token counts come from Claude Code's own transcripts in `~/.claude/projects`.
- Bluetooth has no pairing, so someone nearby could connect and see agent names and status.
  They can't tap anything: simulated touches are only accepted over USB.

## Built with Claude Code

Claude Code agents wrote, flashed and tested this firmware, and you can keep going the same way.
[`CLAUDE.md`](CLAUDE.md) tells an agent how the project works, and the tools let it check its own
work without you:

```sh
tools/deck preview          # render the real UI on the Mac, no board needed
tools/deck snap             # screenshot of the real screen
tools/deck tap 240 300      # simulated touch (USB)
tools/deck gif showcase     # animated GIF of a fixture, like the one above
tools/deck help             # everything else
```

## Remove it

```sh
tools/deck hooks --uninstall
tools/deck bridge uninstall
```

## License

An unofficial community project, not made or endorsed by Anthropic.

MIT, see [LICENSE](LICENSE). Two Waveshare libraries in `firmware/lib/` keep their own licenses
(BSD and Apache 2.0). The screen font is [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono),
converted to bitmaps in `firmware/src/fonts/` under the SIL Open Font License 1.1
([OFL.txt](firmware/src/fonts/OFL.txt)).
