# Claude Buddy

Clawd, the Claude Code mascot, on a round desk display that shows what your
Claude Code agents are doing. An agent is a running session or a subagent
that a session has working for it.

![Claude Buddy on a desk, showing one working agent as Clawd cooking](docs/claude-buddy.jpg)

- **Headline**: "2 working" (orange), or "no sessions" (grey) when nothing
  is working
- **The Clawds**: one Clawd per working agent. An agent working alone gets a
  whole animated scene, chosen by what it is doing: building in a hard hat
  while it edits files or runs commands, posting a letter while it writes a
  reply or hands work to a subagent, and cooking otherwise. Several agents
  share the screen as plain Clawds that shrink as more start, and up to 12
  fit. With nothing working, Clawd juggles. Idle sessions are not shown: the
  Mac leaves them out of what it sends. A session running a `/loop` carries a
  circular arrow. The scene hops when an agent finishes. A single grey Clawd
  sits with its eyes shut when the Mac isn't sending anything
- **Agent line**: one agent at a time, marked by a bar under its Clawd. It
  shows what the agent is doing and a status such as `Editing · 2m`
  or `Running · 40s`
- **Swipe** left or right to step through the agents; a tap also moves to the
  next. Left alone, the selection moves every 5 s through the working agents.
  It holds still for 30 s after a touch
- The screen dims after 10 min with nothing working; any touch wakes it
- **Not set up**: plugged into a computer that sends nothing for 15 s, it
  shows a QR code that leads to the [Mac side](#mac-side) instructions. On a
  charger, or while the Mac sleeps, it shows the sleeping Clawd instead

## Fixed text

The headline and status come from a fixed vocabulary in the firmware, so they
can't overflow the round panel. The name comes from the Mac and gets two
lines:

| | words | worst case |
|---|---|---|
| headline (20px) | `N working`, `all N idle`, `idle`, `no sessions`, `zzz`, `set me up` | `no sessions`, 116px |
| status (14px) | Idle, Working, Thinking, Writing, Editing, Reading, Running, Searching, Browsing, Delegating + `· 45s/12m/5h/3d/9d+` | `Delegating · 59m`, about 127px of 150 |
| name (16px) | what the agent is doing, capped at 32 ASCII chars by the Mac | 32 typical chars, about 272px over two 184px lines |

The firmware keeps `all N idle`, `idle` and the Idle status for idle
sessions, drawn as a strip of small dim Clawds. The Mac does not send idle
sessions today, so these do not appear unless you raise `MAX_IDLE` in
`host/claude_buddy.py`.

Widths are measured from the font tables in `firmware/main/fonts`. Labels
never scroll or ellipsize. The name wraps at word boundaries, and anything
past two lines is clipped. A session's name is its `/rename` name if you set
one, then the title Claude Code gives the session from its first prompts, then
the project folder. A subagent's name is the task description its session
gave it. The Mac cuts names at a word boundary to fit 32 characters.

## Art

The Clawd art comes from Autonomous's
[openharness](https://github.com/autonomous-ai/openharness) (MIT), which drew
it for the 466 px screen of its Harness Device. The source frames and their
license are in `firmware/assets/clawd`. `firmware/tools/gen_clawd_sprites.py`
scales them for this 240 px panel and writes `firmware/main/clawd_sprites.c`,
which is checked in. Run it again only if you change the art or the scales; it
needs Pillow (`pip install pillow`).

## Hardware

Seeed XIAO ESP32-C6 + Seeed Round Display for XIAO (GC9A01A 240x240, CHSC6X
touch). The display and touch drivers are copied from `../now-playing`
(GPLv3), so this project is GPLv3 too; see `LICENSE`.

## Mac side

`host/claude_buddy.py` uses only the standard library and runs on the system
`/usr/bin/python3`. It reads `~/.claude/sessions/*.json`, which Claude Code
keeps for each running session, plus the tail of each busy session's
transcript to tell editing from running from thinking. A session in a
container that shares `~/.claude` counts as running while its files have
changed recently, because its process ID means nothing on the Mac. It also lists each
session's `subagents/` folder. A subagent counts as working until its
`meta.json` says `finished`, or its transcript has been quiet for 10 minutes.
It sends one JSON line a second to the display. No hooks, no Claude Code settings
changes.

```bash
cd host
./claude_buddy.py --print     # see what it would send
./install.sh                  # run at login (LaunchAgent); log: ~/Library/Logs/claude-buddy.log
./install.sh uninstall
```

It probes `/dev/cu.usbmodem*` for a device that answers `CB:ACK`, so it
coexists with other USB serial gadgets. Only one program can hold the port, so
quit NowPlayingDisplay (or anything else using it) first.

To use it on another Mac, clone this repo and run `host/install.sh`. The
firmware works with whichever Mac it's plugged into.

## Firmware

Prebuilt: grab `claude-buddy-esp32c6.bin` from the
[latest release](https://github.com/gxlabs/claude-buddy/releases/latest) and
flash it to offset `0x0`:

```bash
esptool.py --chip esp32c6 --port /dev/cu.usbmodem* write_flash 0x0 claude-buddy-esp32c6.bin
```

From source, with ESP-IDF 5.5:

```bash
cd firmware
idf.py set-target esp32c6
idf.py build
idf.py -p /dev/cu.usbmodem* flash
```

If flashing says the port is busy, stop the feeder first
(`launchctl bootout gui/$(id -u)/com.claude-buddy.host`) and run
`host/install.sh` again afterwards.

### Protocol

Mac to device, newline-terminated JSON, about once a second:

```json
{"s":[{"i":"16ed6433","n":"Fix login redirect","k":"edit","t":125}]}
```

One entry per agent, at most 12. Idle sessions are left out (`MAX_IDLE` in
the host script). `i` is a stable id (at most 8 chars) that keeps the selection on the same agent between frames.
`n` is the name (at most 32 chars), `k` one of `idle work think write edit
read bash search web agent`, and `t` the number of seconds in that state. The
device turns the code into a word; unknown codes show as Working. A session
running a `/loop` also carries `"l":1`.

A line containing only `?` is a probe, and the device answers `CB:ACK`. With no
frame for 6 s the display falls back to its sleeping state.

| File | |
|---|---|
| `firmware/main/clawd_art.c` | drawing Clawd and laying out the scene (plain C, no LVGL) |
| `firmware/main/clawd_sprites.c` | the Clawd art, generated by `firmware/tools/gen_clawd_sprites.py` |
| `firmware/main/clawd.c` | stepped animation, canvas |
| `firmware/main/ui.c` | layout, agent selection and swipe, backlight |
| `firmware/main/link.c` | USB-Serial-JTAG line reader and JSON parsing |
| `firmware/main/xiao_c6_*.c` | display and touch drivers (from now-playing) |
| `host/claude_buddy.py` | Mac-side feeder |
| `host/install.sh` | LaunchAgent installer |
