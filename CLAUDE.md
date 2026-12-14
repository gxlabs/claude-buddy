# Claude Buddy

Round ESP32-C6 desk display (Seeed XIAO ESP32-C6 + Round Display) showing the
state of this Mac's Claude Code sessions. Two halves:

- `host/` — Mac-side feeder (`claude_buddy.py`, stdlib only, system
  `/usr/bin/python3`) that reads `~/.claude/sessions/*.json` and streams JSON
  lines over USB serial. Installed as a LaunchAgent by `host/install.sh`.
- `firmware/` — ESP-IDF 5.5 firmware. The device is usually already flashed;
  it works with whichever Mac it's plugged into.

## Setting up on a new Mac (the common task)

When the user has just cloned this repo and asks to "set it up" / "get it
running", do this — no firmware build needed:

1. Make sure `/usr/bin/python3` works (`/usr/bin/python3 --version`). On a
   fresh Mac it prompts for Command Line Tools; if so, tell the user to run
   `xcode-select --install` and wait for it to finish.
2. Dry run: `host/claude_buddy.py --print` — should print the JSON frame it
   would send (one entry per running Claude Code session, including this one,
   plus one per working subagent).
3. Install: `host/install.sh`. This writes
   `~/Library/LaunchAgents/com.claude-buddy.host.plist` with the **absolute
   path** of `claude_buddy.py`, so the clone must stay where it is (re-run
   `install.sh` if it moves).
4. Verify: `launchctl print gui/$(id -u)/com.claude-buddy.host | grep state`
   and `tail ~/Library/Logs/claude-buddy.log`. With the display plugged in,
   the log should show it found the device (it probes `/dev/cu.usbmodem*` for
   a `CB:ACK` reply).

If the device isn't found: only one process can hold the serial port — check
for NowPlayingDisplay or another serial monitor (`lsof /dev/cu.usbmodem*`).

Uninstall: `host/install.sh uninstall`.

## Flashing firmware (only if changing it)

Needs ESP-IDF 5.5 (`. $IDF_PATH/export.sh` or the user's `get_idf` alias).
Stop the feeder first so it releases the port:

```bash
launchctl bootout gui/$(id -u)/com.claude-buddy.host
cd firmware && idf.py set-target esp32c6 && idf.py build && idf.py -p /dev/cu.usbmodem* flash
cd .. && host/install.sh
```

On Glen's main Mac the IDF venv was built with Homebrew Python 3.13, so put
`/opt/homebrew/opt/python@3.13/libexec/bin` first on `PATH` before sourcing
`~/esp/esp-idf-v5.5/export.sh` (with system Python 3.9 it can't find the env).

## Cutting a release

```bash
cd firmware && idf.py build && idf.py merge-bin -o claude-buddy-esp32c6.bin
gh release create vX.Y build/claude-buddy-esp32c6.bin --title "vX.Y — ..." --notes "..."
```

Keep the asset name `claude-buddy-esp32c6.bin`: the site page
(gxlabs.github.io `claude-buddy/index.html`) and the README link to
`releases/latest/download/claude-buddy-esp32c6.bin`.

`managed_components/`, `build/` and `sdkconfig` are gitignored; `idf.py`
regenerates them from `dependencies.lock` and `sdkconfig.defaults`.

## Conventions

- Status and headline words come from a fixed vocabulary in the firmware;
  see the README's "Fixed text" table before adding words (widths are
  measured against the round panel).
- Names come from the host, capped at 32 ASCII chars there; the device wraps
  them over two lines.
- Size limits are duplicated: `MAX_AGENTS`, `NAME_MAX` and `ID_MAX` in
  `host/claude_buddy.py` must match `firmware/main/buddy.h`.
- `firmware/main/clawd_sprites.c` is generated; change
  `firmware/tools/gen_clawd_sprites.py` or the art in `firmware/assets/clawd`
  (MIT, from Autonomous's openharness) and run the script (needs Pillow).
- License is GPLv3 (display/touch drivers came from the GPLv3 now-playing
  project) — keep it that way.
