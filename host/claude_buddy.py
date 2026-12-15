#!/usr/bin/env python3
"""Feeds Claude Code session status to the Claude Buddy round display over USB.

Stdlib only, so it runs on any Mac's /usr/bin/python3 with nothing to install.

Where the data comes from (all local, read-only):
  ~/.claude/sessions/<pid>.json            one per running Claude Code session:
                                           name, cwd, status (busy/idle), since when
  ~/.claude/projects/*/<sessionId>.jsonl   the session transcript: last tool call,
                                           to tell editing from running from thinking
  ~/.claude/projects/*/<sessionId>/subagents/agent-<id>.{jsonl,meta.json}
                                           one pair per subagent the session
                                           started: its transcript, and its task
                                           description and whether it finished

Once a second it sends one JSON line to the device, one entry per agent (each
session, plus each subagent still working for it):
  {"s":[{"i":"16ed6433","n":"Fix login redirect","k":"edit","t":125}, ...]}
A session running a /loop also carries "l":1, and gets a circular arrow.

The device owns every status word it displays; this side only sends an id, an
ASCII name saying what the agent is doing (NAME_MAX chars, which the display
wraps over two lines), a kind code and a duration.

Run it in the foreground with --print to see what it would send.
"""
import glob
import json
import os
import select
import signal
import sys
import termios
import time
import tty

CLAUDE_DIR = os.path.expanduser("~/.claude")
SEND_EVERY_S = 1.0
PROBE_LIMIT_S = 3.0      # a probe that blocks longer than this is abandoned
PROBE_RETRY_S = 3.0      # wait before probing a silent port again; doubles each
PROBE_RETRY_MAX_S = 60.0 # time up to this, so we don't fill its buffers
MAX_AGENTS = 12  # must match BUDDY_MAX_SESSIONS in firmware/main/buddy.h
MAX_IDLE = 0     # idle sessions aren't sent; the display's strip of minis holds 8
TAIL_BYTES = 64 * 1024
NAME_MAX = 32    # must match BUDDY_NAME_MAX in firmware/main/buddy.h
ID_MAX = 8       # must match BUDDY_ID_MAX
# A subagent whose transcript has been quiet this long is taken to be gone
# (interrupted without being marked finished). Ten minutes is the longest a
# single foreground tool call can run.
SUBAGENT_QUIET_S = 600
# A session in a container shares ~/.claude with this Mac but not its process
# table, so its pid says nothing here. It counts as running while its session
# file or transcripts have changed this recently instead.
REMOTE_BUSY_QUIET_S = 30 * 60
REMOTE_IDLE_QUIET_S = 12 * 3600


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


def last_activity(d, transcript):
    """When a session last wrote anything: its file, transcript or subagents."""
    last = (d.get("updatedAt") or d.get("startedAt") or 0) / 1000.0
    if transcript:
        logs = glob.glob(os.path.join(transcript[:-len(".jsonl")], "subagents", "agent-*.jsonl"))
        for path in [transcript] + logs:
            try:
                last = max(last, os.stat(path).st_mtime)
            except OSError:
                pass
    return last


_transcript_cache = {}  # path -> ((mtime, size), kind)

TOOL_KINDS = {
    "Edit": "edit", "MultiEdit": "edit", "Write": "edit", "NotebookEdit": "edit",
    "Read": "read",
    "Bash": "bash",
    "Grep": "search", "Glob": "search", "LSP": "search",
    "WebSearch": "web", "WebFetch": "web",
    "Agent": "agent", "Task": "agent", "Workflow": "agent",
}


_transcript_paths = {}  # session id -> transcript path


def find_transcript(session_id):
    path = _transcript_paths.get(session_id)
    if path is None and session_id:
        paths = glob.glob(os.path.join(CLAUDE_DIR, "projects", "*", f"{session_id}.jsonl"))
        if paths:
            path = _transcript_paths[session_id] = paths[0]
    return path


def read_activity(path):
    """Kind code for what a busy agent is doing, from its transcript tail."""
    if not path:
        return "work"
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


_loop_state = {}  # transcript path -> [bytes read so far, is a loop]

LOOP_MARKS = (b"/loop</command-name>", b'"name":"ScheduleWakeup"', b"scheduled_task_fire")


def read_loop(path):
    """Whether a session is running a /loop, from its transcript.

    The latest of these decides: a /loop prompt or a scheduled wake-up firing
    (a loop), or a ScheduleWakeup call (a loop unless it stops one). Reads the
    whole transcript once, then only what was appended.
    """
    if not path:
        return False
    state = _loop_state.setdefault(path, [0, False])
    try:
        if os.stat(path).st_size < state[0]:
            state[:] = [0, False]
        with open(path, "rb") as f:
            f.seek(state[0])
            data = f.read()
    except OSError:
        return state[1]
    end = data.rfind(b"\n") + 1  # leave a half-written last line for next time
    state[0] += end
    for raw in data[:end].splitlines():
        if not any(mark in raw for mark in LOOP_MARKS):
            continue
        try:
            entry = json.loads(raw)
        except ValueError:
            continue
        etype = entry.get("type")
        content = (entry.get("message") or {}).get("content")
        if etype == "system" and entry.get("subtype") == "scheduled_task_fire":
            state[1] = True
        elif etype == "user" and isinstance(content, str):
            if "<command-name>/loop</command-name>" in content:
                state[1] = True
        elif etype == "assistant" and isinstance(content, list):
            for block in content:
                if block.get("type") == "tool_use" and block.get("name") == "ScheduleWakeup":
                    state[1] = not (block.get("input") or {}).get("stop")
    return state[1]


_finished_subagents = set()  # meta paths; finished is final, so never re-read


def collect_subagents(transcript, now):
    """Entries for the subagents of one session that are still working."""
    agents = []
    if not transcript:
        return agents
    pattern = os.path.join(transcript[:-len(".jsonl")], "subagents", "agent-*.meta.json")
    for meta_path in glob.glob(pattern):
        if meta_path in _finished_subagents:
            continue
        log_path = meta_path[:-len(".meta.json")] + ".jsonl"
        try:
            if now - os.stat(log_path).st_mtime > SUBAGENT_QUIET_S:
                continue
            meta_stat = os.stat(meta_path)
            with open(meta_path) as f:
                meta = json.load(f)
        except (OSError, ValueError):
            continue
        if not isinstance(meta, dict):
            continue
        if meta.get("finished"):
            _finished_subagents.add(meta_path)
            continue
        started = getattr(meta_stat, "st_birthtime", meta_stat.st_mtime)
        agent_id = os.path.basename(log_path)[len("agent-"):-len(".jsonl")]
        kind = read_activity(log_path)
        agents.append({
            "i": agent_id[-ID_MAX:],
            "n": short_name(meta.get("description") or meta.get("agentType") or "agent"),
            "k": "work" if kind == "idle" else kind,
            "t": max(0, int(now - started)),
            "_since": started,
        })
    agents.sort(key=lambda a: a["_since"])
    return agents


def collect_agents():
    now = time.time()
    sessions = []
    for path in glob.glob(os.path.join(CLAUDE_DIR, "sessions", "*.json")):
        try:
            with open(path) as f:
                d = json.load(f)
        except (OSError, ValueError):
            continue
        pid = d.get("pid")
        if not isinstance(pid, int):
            continue
        session_id = str(d.get("sessionId") or "")
        transcript = find_transcript(session_id)
        working = d.get("status") == "busy"
        domain = str(d.get("pidDomain") or sys.platform)
        pane = None
        if domain == sys.platform:
            if not pid_alive(pid):
                continue
        else:
            quiet = REMOTE_BUSY_QUIET_S if working else REMOTE_IDLE_QUIET_S
            if now - last_activity(d, transcript) > quiet:
                continue
            if d.get("tmux"):
                pane = (domain, d["tmux"])

        # A name the user gave it, or the title Claude Code wrote from what
        # the session is about; failing both, the project folder.
        cwd = d.get("cwd") or ""
        if d.get("nameSource") in ("user", "auto") and d.get("name"):
            name = d["name"]
        else:
            name = os.path.basename(cwd.rstrip("/")) or d.get("name") or "claude"

        since_ms = d.get("statusUpdatedAt") or d.get("updatedAt") or d.get("startedAt") or now * 1000

        sessions.append({
            "i": session_id[:ID_MAX] or str(pid),
            "n": short_name(name),
            "k": read_activity(transcript) if working else "idle",
            "t": max(0, int(now - since_ms / 1000.0)),
            **({"l": 1} if read_loop(transcript) else {}),
            "_since": since_ms,
            "_subagents": collect_subagents(transcript, now),
            "_pane": pane,
            "_started": d.get("startedAt") or 0,
        })

    # A container session that was killed leaves its file behind; the session
    # that replaced it in the same tmux pane is the live one.
    newest = {}
    for s in sessions:
        if s["_pane"]:
            newest[s["_pane"]] = max(newest.get(s["_pane"], 0), s["_started"])
    sessions = [s for s in sessions if not s["_pane"] or s["_started"] == newest[s["_pane"]]]
    for s in sessions:
        del s["_pane"], s["_started"]

    # Sessions with anything working first; within each group, most recently
    # changed first. Each session's subagents follow it.
    sessions.sort(key=lambda s: (s["k"] == "idle" and not s["_subagents"], -s["_since"]))
    agents, idle = [], 0
    for s in sessions:
        for a in [s] + s.pop("_subagents"):
            del a["_since"]
            if a["k"] == "idle":
                idle += 1
                if idle > MAX_IDLE:
                    continue
            agents.append(a)
    return agents[:MAX_AGENTS]


# ── Serial (raw termios; the ESP32's USB-Serial-JTAG ignores baud) ──

class Device:
    def __init__(self):
        self.fd = None
        self.path = None
        self._retry = {}  # silent port -> (earliest next probe, delay after that)

    def _open(self, path):
        fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            # TCSANOW, not the default TCSAFLUSH: that one waits for queued
            # output to drain, which is forever on a device that never reads
            # its serial port (our own probes are what queue up there).
            tty.setraw(fd, termios.TCSANOW)
            attrs = termios.tcgetattr(fd)
            attrs[2] |= termios.CLOCAL
            termios.tcsetattr(fd, termios.TCSANOW, attrs)
        except termios.error:
            pass
        return fd

    def _probe(self, path):
        """Open `path` and check a Claude Buddy answers. Returns fd or None.

        Other usbmodem devices get probed too, and one that ignores its serial
        port can make a tty call block, so an alarm bounds the whole probe.
        """
        fd = None
        signal.setitimer(signal.ITIMER_REAL, PROBE_LIMIT_S)
        try:
            fd = self._open(path)
            termios.tcflush(fd, termios.TCIOFLUSH)
            os.write(fd, b"\n?\n")
            buf = b""
            deadline = time.time() + 1.0
            while time.time() < deadline:
                r, _, _ = select.select([fd], [], [], 0.1)
                if r:
                    buf += os.read(fd, 256)
                    if b"CB:ACK" in buf:
                        signal.setitimer(signal.ITIMER_REAL, 0)
                        return fd
            # Nobody read the probe: drop it so it can't hold up the close.
            termios.tcflush(fd, termios.TCOFLUSH)
        except OSError:  # includes the alarm's TimeoutError
            pass
        try:
            if fd is not None:
                os.close(fd)
        except OSError:
            pass
        signal.setitimer(signal.ITIMER_REAL, 0)
        return None

    def connect(self):
        paths = sorted(glob.glob("/dev/cu.usbmodem*"))
        for gone in set(self._retry) - set(paths):
            del self._retry[gone]
        for path in paths:
            due, delay = self._retry.get(path, (0.0, PROBE_RETRY_S))
            if time.time() < due:
                continue
            fd = self._probe(path)
            if fd is not None:
                self._retry.pop(path, None)
                self.fd, self.path = fd, path
                log(f"connected to {path}")
                return True
            self._retry[path] = (time.time() + delay, min(delay * 2, PROBE_RETRY_MAX_S))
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


def _on_alarm(signum, frame):
    raise TimeoutError("serial port call blocked")


def log(msg):
    print(time.strftime("%H:%M:%S"), msg, flush=True)


def main():
    if "--print" in sys.argv:
        print(json.dumps({"s": collect_agents()}, ensure_ascii=False, indent=2))
        return

    signal.signal(signal.SIGALRM, _on_alarm)
    dev = Device()
    while True:
        if dev.fd is None and not dev.connect():
            time.sleep(3)
            continue
        line = json.dumps({"s": collect_agents()}, ensure_ascii=False, separators=(",", ":"))
        if dev.send(line):
            time.sleep(SEND_EVERY_S)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
