#!/usr/bin/env python3
"""Feeds Claude Code session status to the Claude Buddy round display over USB.

Stdlib only, so it runs on any Mac's /usr/bin/python3 with nothing to install.

Where the data comes from (all local, read-only):
  ~/.claude/sessions/<pid>.json            one per running Claude Code session:
                                           name, cwd, status (busy/idle), since when
  ~/.claude/projects/*/<sessionId>.jsonl   the session transcript: last tool call,
                                           to tell editing from running from thinking

Once a second it sends one JSON line to the device:
  {"s":[{"n":"zoey-baby","k":"edit","t":125}, ...]}

The device owns every word it displays; this side only sends a short ASCII
name (NAME_MAX chars, which the display guarantees will fit), a kind code and
a duration.

Run it in the foreground with --print to see what it would send.
"""
import glob
import json
import os
import select
import sys
import termios
import time
import tty

CLAUDE_DIR = os.path.expanduser("~/.claude")
SEND_EVERY_S = 1.0
MAX_SESSIONS = 8
TAIL_BYTES = 64 * 1024
NAME_MAX = 10   # must match BUDDY_NAME_MAX in firmware/main/buddy.h


def short_name(text):
    """Printable ASCII, at most NAME_MAX chars, cut cleanly (no ellipsis)."""
    text = "".join(ch for ch in " ".join(str(text).split()) if 0x20 <= ord(ch) < 0x7F)
    if len(text) <= NAME_MAX:
        return text or "claude"
    cut = text[:NAME_MAX]
    # Prefer ending on a word boundary if that keeps most of it.
    for sep in (" ", "-", "_", "."):
        i = cut.rfind(sep)
        if i >= NAME_MAX // 2:
            return cut[:i]
    return cut


# ── Sessions ──────────────────────────────────────────────────────

def pid_alive(pid):
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


_transcript_cache = {}  # path -> ((mtime, size), kind)

TOOL_KINDS = {
    "Edit": "edit", "MultiEdit": "edit", "Write": "edit", "NotebookEdit": "edit",
    "Read": "read",
    "Bash": "bash",
    "Grep": "search", "Glob": "search", "LSP": "search",
    "WebSearch": "web", "WebFetch": "web",
    "Agent": "agent", "Task": "agent", "Workflow": "agent",
}


def read_activity(session_id):
    """Kind code for what a busy session is doing, from its transcript tail."""
    paths = glob.glob(os.path.join(CLAUDE_DIR, "projects", "*", f"{session_id}.jsonl"))
    if not paths:
        return "work"
    path = paths[0]
    try:
        st = os.stat(path)
    except OSError:
        return "work"
    key = (st.st_mtime, st.st_size)
    cached = _transcript_cache.get(path)
    if cached and cached[0] == key:
        return cached[1]

    kind = "work"
    try:
        with open(path, "rb") as f:
            f.seek(max(0, st.st_size - TAIL_BYTES))
            lines = f.read().splitlines()
    except OSError:
        lines = []

    for raw in reversed(lines):
        try:
            entry = json.loads(raw)
        except ValueError:
            continue
        etype = entry.get("type")
        if etype not in ("assistant", "user"):
            continue
        content = (entry.get("message") or {}).get("content")
        if etype == "user":
            # A fresh prompt, or a tool result the model hasn't acted on yet:
            # either way it's thinking about the next step.
            kind = "think"
            break
        if isinstance(content, list):
            tools = [b for b in content if b.get("type") == "tool_use"]
            if tools:
                name = tools[-1].get("name") or ""
                kind = TOOL_KINDS.get(name, "agent" if name.startswith("mcp__") else "work")
            elif any(b.get("type") == "text" for b in content):
                kind = "write"
            else:
                kind = "think"
        break

    _transcript_cache[path] = (key, kind)
    return kind


def collect_sessions():
    now = time.time()
    sessions = []
    for path in glob.glob(os.path.join(CLAUDE_DIR, "sessions", "*.json")):
        try:
            with open(path) as f:
                d = json.load(f)
        except (OSError, ValueError):
            continue
        pid = d.get("pid")
        if not isinstance(pid, int) or not pid_alive(pid):
            continue

        cwd = d.get("cwd") or ""
        if d.get("nameSource") == "user" and d.get("name"):
            name = d["name"]
        else:
            name = os.path.basename(cwd.rstrip("/")) or d.get("name") or "claude"

        working = d.get("status") == "busy"
        since_ms = d.get("statusUpdatedAt") or d.get("updatedAt") or d.get("startedAt") or now * 1000

        sessions.append({
            "n": short_name(name),
            "k": read_activity(d.get("sessionId", "")) if working else "idle",
            "t": max(0, int(now - since_ms / 1000.0)),
            "_since": since_ms,
        })

    # Working first; within each group, most recently changed first.
    sessions.sort(key=lambda s: (s["k"] == "idle", -s["_since"]))
    for s in sessions:
        del s["_since"]
    return sessions[:MAX_SESSIONS]


# ── Serial (raw termios; the ESP32's USB-Serial-JTAG ignores baud) ──

class Device:
    def __init__(self):
        self.fd = None
        self.path = None

    def _open(self, path):
        fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            tty.setraw(fd)
            attrs = termios.tcgetattr(fd)
            attrs[2] |= termios.CLOCAL
            termios.tcsetattr(fd, termios.TCSANOW, attrs)
        except termios.error:
            pass
        return fd

    def _probe(self, path):
        """Open `path` and check a Claude Buddy answers. Returns fd or None."""
        try:
            fd = self._open(path)
        except OSError:
            return None
        try:
            termios.tcflush(fd, termios.TCIOFLUSH)
            os.write(fd, b"\n?\n")
            buf = b""
            deadline = time.time() + 1.0
            while time.time() < deadline:
                r, _, _ = select.select([fd], [], [], 0.1)
                if r:
                    buf += os.read(fd, 256)
                    if b"CB:ACK" in buf:
                        return fd
        except OSError:
            pass
        os.close(fd)
        return None

    def connect(self):
        for path in sorted(glob.glob("/dev/cu.usbmodem*")):
            fd = self._probe(path)
            if fd is not None:
                self.fd, self.path = fd, path
                log(f"connected to {path}")
                return True
        return False

    def send(self, line):
        data = (line + "\n").encode("utf-8")
        try:
            while data:
                _, w, _ = select.select([], [self.fd], [], 1.0)
                if not w:
                    raise OSError("write timed out")
                n = os.write(self.fd, data)
                data = data[n:]
            # Drain anything the device says so the buffer never fills.
            while select.select([self.fd], [], [], 0)[0]:
                if not os.read(self.fd, 1024):
                    break
            return True
        except OSError as e:
            log(f"lost {self.path}: {e}")
            self.close()
            return False

    def close(self):
        if self.fd is not None:
            try:
                os.close(self.fd)
            except OSError:
                pass
        self.fd = self.path = None


def log(msg):
    print(time.strftime("%H:%M:%S"), msg, flush=True)


def main():
    if "--print" in sys.argv:
        print(json.dumps({"s": collect_sessions()}, ensure_ascii=False, indent=2))
        return

    dev = Device()
    while True:
        if dev.fd is None and not dev.connect():
            time.sleep(3)
            continue
        line = json.dumps({"s": collect_sessions()}, ensure_ascii=False, separators=(",", ":"))
        if dev.send(line):
            time.sleep(SEND_EVERY_S)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
