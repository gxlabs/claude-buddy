# Claude Buddy

A little Claude on a round desk display that shows what your Claude Code
sessions are doing.

- **Headline**: "2 working" (orange) or "all 4 idle" (grey)
- **The spark**: a chunky 8-bit sprite (20x20 pixels at 5px each). It ticks
  round one notch every 0.4 s while anything is working, does a slow two-frame
  breathe and the odd blink when everything is idle, hops a pixel when a
  session finishes, and goes grey with its eyes shut when the Mac isn't
  sending it anything
- **Session line**: one session at a time, rotating every 5 s (tap to skip).
  It shows the session name and a status such as `Editing · 2m`,
  `Running · 40s` or `Idle · 3h`
- **Dots**: one per session, orange for working, grey for idle
- The screen dims after 10 min with nothing working; any touch wakes it

## Fixed text

Everything on screen comes from a fixed vocabulary in the firmware, so nothing
can overflow the round panel:

| | words | worst case |
|---|---|---|
| headline (20px) | `N working`, `all N idle`, `idle`, `no sessions`, `zzz` | `no sessions`, 116px |
| status (16px) | Idle, Working, Thinking, Writing, Editing, Reading, Running, Searching, Browsing, Delegating + `· 45s/12m/5h/3d/9d+` | `Delegating · 59m`, 139px of 170 |
| name (16px) | session name, capped at 10 ASCII chars by the Mac | 10 x `W`, 180px of 184 |

Widths are measured from the font tables in `firmware/main/fonts`. Labels clip
as a last resort and never scroll or ellipsize. A session name is the
`/rename` name if you set one, otherwise the project folder; it's cut at a
word boundary to fit, so `stretchi-ios` shows as `stretchi`.

## Hardware

Seeed XIAO ESP32-C6 + Seeed Round Display for XIAO (GC9A01A 240x240, CHSC6X
touch). The display and touch drivers are copied from `../now-playing`
(GPLv3), so this project is GPLv3 too; see `LICENSE`.

## Mac side

`host/claude_buddy.py` uses only the standard library and runs on the system
`/usr/bin/python3`. It reads `~/.claude/sessions/*.json`, which Claude Code
keeps for each running session, plus the tail of each busy session's transcript to tell editing from running
from thinking. It
sends one JSON line a second to the display. No hooks, no Claude Code settings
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

To use it on another Mac, copy this folder over and run `host/install.sh`. The
firmware works with whichever Mac it's plugged into.

## Firmware

ESP-IDF 5.5.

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
{"s":[{"n":"zoey-baby","k":"edit","t":125}]}
```

`n` is the name (at most 10 chars), `k` one of `idle work think write edit
read bash search web agent`, and `t` the number of seconds in that state. The
device turns the code into a word; unknown codes show as Working.

A line containing only `?` is a probe, and the device answers `CB:ACK`. With no
frame for 6 s the display falls back to its sleeping state.

| File | |
|---|---|
| `firmware/main/spark.c` | the 8-bit Claude sprite (rasteriser, stepped animation) |
| `firmware/main/ui.c` | layout, session rotation, backlight |
| `firmware/main/link.c` | USB-Serial-JTAG line reader and JSON parsing |
| `firmware/main/xiao_c6_*.c` | display and touch drivers (from now-playing) |
| `host/claude_buddy.py` | Mac-side feeder |
| `host/install.sh` | LaunchAgent installer |
