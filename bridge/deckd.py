#!/usr/bin/env python3
"""
deckd — bridges Claude Code hooks to the ESP32 desk screen over USB serial or Bluetooth LE,
and gives agents (via tools/deck) a way to test the device without a human.

  Claude Code hooks --curl--> POST /event --> deckd --USB serial or BLE--> ESP32
  ESP32 card tap -----link--> deckd --> agent page on the deck ("watch" -> "det" in each state)
  page buttons -------link--> deckd --> orca terminal switch / Esc to that agent's terminal
  answer buttons -----link--> deckd --> "1" / Esc / option digit, typed into that terminal
  reply buttons ------link--> deckd --> a suggested reply + Enter, typed into that terminal

USB wins whenever the board is plugged in; Bluetooth is used only while no USB port exists.
Snaps and device logs need USB (the firmware sends them on serial only).

HTTP API on 127.0.0.1:7777 (used by tools/deck):
  GET  /            current state JSON          GET  /status   link + firmware info
  GET  /logs?n=200  recent device text output   POST /event    Claude Code hook payload
  POST /send        raw JSON line to device     POST /fixture  pin a fake state (body) / DELETE /fixture
  POST /snap        screenshot -> {"png": path} POST /release  close serial port (before flashing)
  POST /resume      reopen serial port

Needs pyserial + bleak, kept in bridge/.venv (`tools/deck bridge deps`). Any python can start
it: it re-runs itself with the venv's python when that exists.
  python3 bridge/deckd.py [--demo]
"""
import asyncio
import base64
import collections
import fnmatch
import glob
import json
import os
import struct
import subprocess
import sys
import threading
import shutil
import time
import zlib
from datetime import datetime, timedelta
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

_VENV_PY = os.path.join(os.path.dirname(os.path.abspath(__file__)), ".venv", "bin", "python")
if os.path.exists(_VENV_PY) and os.path.realpath(sys.prefix) != os.path.realpath(os.path.dirname(os.path.dirname(_VENV_PY))):
    # launchd's plist points at PlatformIO's python; hop into the venv that has bleak
    os.execv(_VENV_PY, [_VENV_PY, os.path.abspath(__file__), *sys.argv[1:]])

import serial
from serial.tools import list_ports

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from png565 import write_png  # noqa: E402

HTTP_PORT = int(os.environ.get("DECK_HTTP_PORT", "7777"))
BAUD = 115200
MAX_SESSIONS = 6
DONE_TTL = 20 * 60
HEARTBEAT = 3.0
ORCA = shutil.which("orca") or "/Applications/Orca.app/Contents/Resources/bin/orca"
# Buttons that type into an agent's terminal (answers, replies, interrupt) need Orca's CLI.
# Without it the deck still shows everything, and those buttons stay hidden or greyed out.
HAS_ORCA = os.access(ORCA, os.X_OK) and not os.environ.get("DECK_NO_ORCA")
CONFIG = os.path.expanduser("~/.config/claude-deck/config.json")  # {"replies": bool, "terminal": app}


def config():
    try:
        with open(CONFIG) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


# the app "open on Mac" brings forward; launchd passes no env, so the config file can set it too
TERMINAL_APP = os.environ.get("DECK_TERMINAL") or config().get("terminal") or ("Orca" if HAS_ORCA else "Terminal")
CLAUDE = shutil.which("claude") or os.path.expanduser("~/.local/bin/claude")
PROJECTS_DIR = os.path.expanduser("~/.claude/projects")
USAGE_EVERY = 30
PORT_GLOBS = ["/dev/cu.usbmodem*", "/dev/cu.usbserial*", "/dev/cu.wchusbserial*", "/dev/ttyACM*"]
RUN_DIR = os.environ.get("DECK_RUN_DIR", "/tmp/agents-deck")
# Nordic UART Service, must match firmware/src/ble_link.cpp
NUS_SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  # we write
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  # deck notifies

sessions = {}
lock = threading.Lock()
dirty = threading.Event()
outbox = collections.deque()          # raw lines to send to the device
logs = collections.deque(maxlen=2000)  # (ts, text) device text output
link = {"via": None, "port": None, "connected": False, "fw": None, "hello_at": None, "released": False,
        "probing": None}
fixture = {"state": None}
watched = {"id": None}  # session id (8 chars) the deck's agent page is showing
ask_seq = [0]  # numbers each prompt, so a deck tap can only answer the prompt it saw
snap = {"rows": None, "meta": None, "done": threading.Event(), "err": None}


def log(*a):
    print(time.strftime("%H:%M:%S"), "[deckd]", *a, flush=True)


def ascii_only(s, n):
    s = (s or "").encode("ascii", "ignore").decode().strip()
    return s if len(s) <= n else s[: n - 3] + "..."


# ------------------------------------------------------------- session naming
_name_cache = {}


def session_name(cwd):
    """'repo/branch' for git worktrees (Orca gives each agent one), else folder name."""
    cwd = (cwd or "").rstrip("/")
    hit = _name_cache.get(cwd)
    if hit and time.time() - hit[1] < 60:
        return hit[0]
    name = os.path.basename(cwd) or "session"
    try:
        def git(*args):
            return subprocess.run(["git", "-C", cwd, *args], capture_output=True, text=True,
                                  timeout=1).stdout.strip()
        common = git("rev-parse", "--path-format=absolute", "--git-common-dir")
        if common:
            repo = os.path.basename(os.path.dirname(common.rstrip("/"))) if common.endswith(".git") \
                else os.path.basename(common.rstrip("/"))
            branch = git("branch", "--show-current")
            name = f"{repo}/{branch}" if branch else repo
    except Exception:
        pass
    name = ascii_only(name, 30)
    _name_cache[cwd] = (name, time.time())
    return name


# ---------------------------------------------------------------- hook events
def tool_action(ev):
    """'Edit ui.cpp', 'Bash: run the tests'... for the agent page."""
    tool = ev.get("tool_name", "tool")
    inp = ev.get("tool_input") or {}
    if not isinstance(inp, dict):
        return tool
    path = inp.get("file_path") or inp.get("notebook_path")
    arg = (os.path.basename(path.rstrip("/")) if path else None) or inp.get("description") \
        or inp.get("pattern") or inp.get("query") or inp.get("url") or inp.get("command") or ""
    return f"{tool} {arg}".strip() if path else (f"{tool}: {arg}" if arg else tool)


def _prompt_for(ev):
    """The deck's view of a PermissionRequest: k = "perm" (ALLOW / DENY), "ask" (Claude's question,
    one button per option) or "mac" (shown, but only answerable on the Mac). Keys verified on
    Claude Code 2.1.312: "1" is always Yes and Esc is No (No's number moves with the menu); a
    digit picks a question option right away, but only for one single-select question."""
    tool = ev.get("tool_name", "tool")
    inp = ev.get("tool_input") or {}
    ask_seq[0] += 1
    q = {"q": ask_seq[0]}
    if tool == "AskUserQuestion":
        qs = inp.get("questions") or [{}]
        opts = [o.get("label", "") for o in qs[0].get("options") or []]
        easy = len(qs) == 1 and not qs[0].get("multiSelect") and 1 <= len(opts) <= 4
        q.update(k="ask" if easy else "mac", h=ascii_only(qs[0].get("header") or "Question", 30).upper(),
                 b=ascii_only(qs[0].get("question", ""), 120))
        if easy:
            q["o"] = [ascii_only(o, 30) for o in opts]
        return q
    if tool == "ExitPlanMode":  # its menu picks a permission mode: too much for two buttons
        return {**q, "k": "mac", "h": "PLAN READY", "b": "Review the plan on the Mac"}
    what = inp.get("command") or inp.get("file_path") or inp.get("url") or inp.get("description") \
        or tool_action(ev) if isinstance(inp, dict) else tool
    return {**q, "k": "perm", "h": ascii_only(f"Allow {tool.split('__')[-1]}?", 30).upper(), "b": ascii_only(" ".join(str(what).split()), 120),
            "o": ["ALLOW", "DENY"]}


def prompt_for(ev):
    q = _prompt_for(ev)
    if not HAS_ORCA:  # shown, but nothing can type the answer: "answer on the Mac"
        q["k"] = "mac"
        q.pop("o", None)
    return q


def last_prompt(path):
    """The newest prompt typed by the user in a transcript, for sessions deckd met mid-turn."""
    try:
        with open(path, "rb") as f:
            f.seek(max(0, os.path.getsize(path) - 4_000_000))
            lines = f.read().splitlines()
    except OSError:
        return ""
    for line in reversed(lines):
        if b'"type":"user"' not in line:
            continue
        try:
            rec = json.loads(line)
        except ValueError:
            continue
        if rec.get("isMeta"):
            continue
        c = (rec.get("message") or {}).get("content")
        if isinstance(c, list):  # tool results are "user" records too
            c = " ".join(b.get("text", "") for b in c if isinstance(b, dict) and b.get("type") == "text")
        c = " ".join((c or "").split())
        if c and not c.startswith("<"):  # <command-name>, <local-command-...>: not typed prompts
            return ascii_only(c, 120)
    return ""


def on_event(ev, term=None):
    sid = ev.get("session_id")
    kind = ev.get("hook_event_name", "")
    if not sid:
        return
    name = session_name(ev.get("cwd"))
    now = time.time()
    with lock:
        if kind == "SessionEnd":
            sessions.pop(sid, None)
        else:
            s = sessions.setdefault(sid, {"id": sid[:8], "n": name, "st": "idle", "d": "", "ts": 0,
                                          "sid": sid, "a": "", "p": "", "t0": None, "took": None,
                                          "paused": None, "ask": None, "rp": None})
            s["n"], s["ts"] = name, now
            if ev.get("cwd"):
                s["cwd"] = ev["cwd"]
            if term:
                s["term"] = term
            if ev.get("transcript_path"):
                s["tp"] = ev["transcript_path"]
            if kind != "Notification":  # Claude's 60 s idle nudge doesn't change what it said
                s["rp"] = None
            if s["paused"] and kind in ("PreToolUse", "PostToolUse", "UserPromptSubmit", "Stop"):
                if s["t0"] is not None:  # waiting on the user isn't thinking time
                    s["t0"] += now - s["paused"]
                s["paused"] = None
            if kind not in ("Notification", "PermissionRequest", "SubagentStop"):
                s["ask"] = None  # anything else means the prompt was answered
            if not s["p"] and kind != "UserPromptSubmit" and ev.get("transcript_path"):
                s["p"] = last_prompt(ev["transcript_path"])
            if kind == "SessionStart":
                s["st"], s["d"], s["a"] = "idle", "ready", "waiting for a prompt"
            elif kind == "UserPromptSubmit":
                s["st"], s["d"], s["a"] = "work", "thinking...", "thinking"
                s["p"] = ascii_only(" ".join((ev.get("prompt") or "").split()), 120)
                s["t0"], s["took"] = now, None
            elif kind in ("PreToolUse", "PostToolUse"):
                s["st"], s["d"] = "work", ascii_only(ev.get("tool_name", "tool"), 36)
                s["a"] = ascii_only(tool_action(ev), 60) if kind == "PreToolUse" else "thinking"
                if s["t0"] is None:  # deckd restarted mid-turn
                    s["t0"] = now
            elif kind == "PermissionRequest":
                s["ask"] = prompt_for(ev)
                s["st"], s["d"] = "need", s["ask"]["h"]
                s["a"] = ascii_only(tool_action(ev), 60)
                s["paused"] = s["paused"] or now
            elif kind == "Notification" and (ev.get("notification_type") == "idle_prompt"
                                             or "waiting for your input" in (ev.get("message") or "")):
                pass  # Claude's 60 s nudge after a finished turn: still "done", replies stay up
            elif kind == "Notification":
                s["st"] = "need"
                if not s["ask"]:  # its "needs your permission" says less than the prompt
                    s["d"] = ascii_only(ev.get("message", "needs you"), 40)
                    s["a"] = ascii_only(ev.get("message", "needs you"), 60)
                s["paused"] = s["paused"] or now
            elif kind == "Stop":
                s["st"], s["d"], s["a"] = "done", "done - your turn", "finished"
                if s["t0"] is not None:
                    s["took"], s["t0"] = int(now - s["t0"]), None
    log(kind, name)
    if kind == "Stop" and watched["id"] == sid[:8]:
        suggest_replies(sid[:8], delay=1.0)  # let the transcript catch up with the hook
    dirty.set()


def snapshot():
    if fixture["state"] is not None:
        st = dict(fixture["state"])
        st.setdefault("t", "state")
        st.setdefault("time", time.strftime("%H:%M"))
        return st
    now = time.time()
    rank = {"need": 0, "work": 1, "idle": 2, "done": 3}
    with lock:
        for k in [k for k, s in sessions.items() if s["st"] == "done" and now - s["ts"] > DONE_TTL]:
            del sessions[k]
        items = sorted(sessions.values(), key=lambda s: (rank.get(s["st"], 9), -s["ts"]))
        out = [{k: s[k] for k in ("id", "n", "st", "d")} for s in items[:MAX_SESSIONS]]
        w = next((s for s in sessions.values() if s["id"] == watched["id"]), None)
        det = detail(w, now) if w else None
    st = {"t": "state", "time": time.strftime("%H:%M"), "s": out}
    if det:
        st["det"] = det
    return st


def detail(s, now):
    """What the agent page shows. el = seconds the current turn has spent thinking (frozen while
    it waits on the user; the last turn's length when done); the deck counts it up while it works."""
    el = int((s["paused"] or now) - s["t0"]) if s["t0"] is not None else (s["took"] or 0)
    mine, total = usage.totals(s["sid"])
    d = {"id": s["id"], "a": s["a"], "p": s["p"], "el": el,
         "td": fmt_tokens(mine[0]), "tw": fmt_tokens(mine[1]),
         "ad": fmt_tokens(total[0]), "aw": fmt_tokens(total[1])}
    if not HAS_ORCA:
        d["ro"] = 1  # the deck greys out interrupt
    if s.get("ask"):
        d["ask"] = s["ask"]
    elif s["st"] == "done" and s.get("rp") and (s["rp"].get("w") or s["rp"].get("o")):
        rp = s["rp"]
        d["ask"] = {"q": rp["q"], "k": "reply", "h": "NOT SENT" if rp.get("e") else "CLAUDE SAID",
                    "b": rp.get("e") or rp.get("m", ""), "o": rp.get("o", [])}
        if rp.get("e"):
            d["ask"]["warn"] = 1
        if rp.get("w"):
            d["ask"]["hint"] = "SUGGESTING REPLIES..."
    return d


# ------------------------------------------------------------- token usage
def fmt_tokens(n):
    if n < 1000:
        return str(n)
    for div, unit in ((1e9, "B"), (1e6, "M"), (1e3, "K")):
        if n >= div:
            v = n / div
            return f"{v:.1f}{unit}" if v < 100 else f"{v:.0f}{unit}"


class Usage:
    """Token totals from the Claude Code transcripts (~/.claude/projects/<proj>/<session>.jsonl,
    subagents under <proj>/<session>/). Reads only what was appended since the last scan.
    Counts input + cache writes + output; cache reads are left out, they dwarf everything else."""

    def __init__(self):
        self.files = {}  # path -> {"off", "sid", "msgs": {message id: (epoch, tokens)}}
        self.sums = {}   # sid -> [today, week]
        self.all = [0, 0]
        self.lock = threading.Lock()

    def totals(self, sid):
        with self.lock:
            return list(self.sums.get(sid, [0, 0])), list(self.all)

    def scan(self):
        cutoff = time.time() - 8 * 86400
        for path in glob.glob(os.path.join(PROJECTS_DIR, "*", "**", "*.jsonl"), recursive=True):
            try:
                if os.path.getmtime(path) < cutoff:
                    continue
                f = self.files.setdefault(path, {"off": 0, "msgs": {},
                    "sid": os.path.relpath(path, PROJECTS_DIR).split(os.sep)[1].removesuffix(".jsonl")})
                if os.path.getsize(path) < f["off"]:  # rewritten
                    f["off"], f["msgs"] = 0, {}
                with open(path, "rb") as fh:
                    fh.seek(f["off"])
                    data = fh.read()
                end = data.rfind(b"\n") + 1  # leave a half-written last line for next time
                f["off"] += end
                for line in data[:end].splitlines():
                    if b'"usage"' in line:
                        self._add(f["msgs"], line)
            except OSError:
                continue
        start = datetime.now().replace(hour=0, minute=0, second=0, microsecond=0)
        day, week = start.timestamp(), (start - timedelta(days=6)).timestamp()
        sums, total = {}, [0, 0]
        for path, f in list(self.files.items()):
            if not os.path.exists(path):
                del self.files[path]
                continue
            acc = sums.setdefault(f["sid"], [0, 0])
            for ts, n in f["msgs"].values():
                if ts >= week:
                    acc[1] += n
                    total[1] += n
                    if ts >= day:
                        acc[0] += n
                        total[0] += n
        with self.lock:
            self.sums, self.all = sums, total

    @staticmethod
    def _add(msgs, line):
        try:
            rec = json.loads(line)
            msg = rec.get("message") or {}
            u = msg.get("usage")
            if not u or rec.get("type") != "assistant":
                return
            ts = datetime.fromisoformat(rec["timestamp"].replace("Z", "+00:00")).timestamp()
            n = (u.get("input_tokens") or 0) + (u.get("cache_creation_input_tokens") or 0) \
                + (u.get("output_tokens") or 0)
            # one API message is logged once per content block: keep the last copy
            msgs[msg.get("id") or rec.get("uuid")] = (ts, n)
        except (ValueError, KeyError, TypeError, AttributeError):
            pass


usage = Usage()


def usage_loop():
    while True:
        t = time.time()
        try:
            usage.scan()
        except Exception as e:
            log("token scan failed:", e)
        if watched["id"]:
            dirty.set()
        time.sleep(max(5, USAGE_EVERY - (time.time() - t)))


# ------------------------------------------------------------- device input
def find_session(short_id):
    with lock:
        return next((dict(s) for s in sessions.values() if s["id"] == short_id), None)


def orca(*args):
    r = subprocess.run([ORCA, *args, "--json"], capture_output=True, text=True, timeout=10)
    out = json.loads(r.stdout or "{}")
    if not out.get("ok"):
        raise RuntimeError((out.get("error") or {}).get("message") or r.stderr.strip() or "orca failed")
    return out["result"]


def terminal_for(s):
    """The agent's Orca terminal: sent by the hook (X-Orca-Terminal), else the only Claude
    terminal Orca has in that worktree (sessions started before the hooks were updated)."""
    if not s:
        return None
    if s.get("term"):
        return s["term"]
    try:
        root = subprocess.run(["git", "-C", s.get("cwd") or "/", "rev-parse", "--show-toplevel"],
                              capture_output=True, text=True, timeout=2).stdout.strip() or s.get("cwd")
        hits = [t["handle"] for t in orca("terminal", "list", "--limit", "500")["terminals"]
                if t.get("worktreePath") == root and t.get("agentIdentity") == "claude"]
        return hits[0] if len(hits) == 1 else None
    except Exception as e:
        log("orca terminal lookup failed:", e)
        return None


def focus_terminal(short_id=None):
    try:
        term = terminal_for(find_session(short_id))
        if term:
            orca("terminal", "switch", "--terminal", term)
        subprocess.run(["osascript", "-e", f'tell application "{TERMINAL_APP}" to activate'],
                       capture_output=True, timeout=5)
    except Exception as e:  # never let this break the link
        log("could not focus", TERMINAL_APP, e)


def interrupt(short_id):
    """Esc in the agent's terminal: Claude Code's own stop key (Ctrl-C would also clear a draft)."""
    s = find_session(short_id)
    term = terminal_for(s)
    if not term:
        return log("interrupt: no Orca terminal found for", short_id)
    try:
        orca("terminal", "send", "--terminal", term, "--text", "\x1b")
    except Exception as e:
        return log("interrupt failed:", e)
    log("interrupted", s["n"])
    end_turn(s["sid"], "interrupted")


def end_turn(sid, why):
    """Esc ends the turn and Claude Code fires no Stop hook for it."""
    with lock:
        live = sessions.get(sid)
        if live and live["st"] in ("work", "need"):
            live["st"], live["d"], live["a"] = "done", why, why
            if live["t0"] is not None:
                live["took"], live["t0"] = int((live["paused"] or time.time()) - live["t0"]), None
            live["paused"], live["ask"] = None, None
    dirty.set()


def prompt_on_screen(term, ask):
    """True while the terminal still shows that menu. Hooks don't say when a prompt is cancelled
    on the Mac, and a key typed after that would land in Claude's input box."""
    lines = orca("terminal", "read", "--terminal", term, "--screen", "--limit", "60")["terminal"]["tail"]
    text = "\n".join(lines)
    first = "1. Yes" if ask["k"] == "perm" else "1. " + ask["o"][0][:20]
    return "Esc to cancel" in text and first in text


def answer(short_id, qid, opt):
    """A deck answer button: "1" (allow) or Esc (deny), or the option's digit for a question."""
    s = find_session(short_id)
    if s and not s.get("ask") and (s.get("rp") or {}).get("q") == qid:
        return send_reply(s, qid, opt)
    ask = s and s.get("ask")
    if not ask or ask["q"] != qid or ask["k"] == "mac" or not 0 <= opt < len(ask["o"]):
        return log("answer: prompt", qid, "is no longer open for", short_id)
    term = terminal_for(s)
    if not term:
        return log("answer: no Orca terminal found for", short_id)
    deny = ask["k"] == "perm" and opt == 1
    try:
        if not prompt_on_screen(term, ask):
            log("answer: prompt not on screen anymore, ignoring tap for", s["n"])
            with lock:
                live = sessions.get(s["sid"])
                if live and live.get("ask") and live["ask"]["q"] == qid:
                    live["ask"] = None
            return dirty.set()
        orca("terminal", "send", "--terminal", term, "--text", "\x1b" if deny else str(opt + 1))
    except Exception as e:
        return log("answer failed:", e)
    log("answered", s["n"], ask["o"][opt])
    if deny:
        return end_turn(s["sid"], "denied")
    with lock:
        live = sessions.get(s["sid"])
        if live and live.get("ask") and live["ask"]["q"] == qid:
            live["ask"], live["st"], live["d"], live["a"] = None, "work", "thinking...", "thinking"
            if live["paused"] and live["t0"] is not None:
                live["t0"] += time.time() - live["paused"]
            live["paused"] = None
    dirty.set()


# ------------------------------------------------------------- suggested replies
REPLY_SYSTEM = (
    "A developer reads a coding agent's last message on a small desk screen and taps one button to "
    "reply. Return only JSON: {\"said\": <what the agent reports or asks, one plain sentence, max 90 "
    "characters>, \"replies\": <up to 3 distinct replies the developer would likely send, each max 24 "
    "characters, plain ASCII, written as the developer talking to the agent>}. Use [] for replies when "
    "the message needs no answer.")


def last_said(path):
    """The text of the newest assistant message in a transcript."""
    try:
        with open(path, "rb") as f:
            f.seek(max(0, os.path.getsize(path) - 2_000_000))
            lines = f.read().splitlines()
    except OSError:
        return ""
    for line in reversed(lines):
        if b'"type":"assistant"' not in line:
            continue
        try:
            c = (json.loads(line).get("message") or {}).get("content")
        except ValueError:
            continue
        text = " ".join(b.get("text", "") for b in c or [] if isinstance(b, dict) and b.get("type") == "text")
        if text.strip():
            return text.strip()
    return ""


def replies_on():
    """Suggested replies cost a small Haiku call per opened page, so they can be turned off."""
    return config().get("replies", True) is not False


def suggest_replies(short_id, delay=0.0):
    """Ask Haiku for reply buttons for a finished agent, once per turn (s["rp"] is the cache)."""
    if not replies_on():
        return
    with lock:
        s = next((s for s in sessions.values() if s["id"] == short_id), None)
        if (not HAS_ORCA or not s or s["st"] != "done" or s.get("rp") or not s.get("tp")
                or fixture["state"] is not None):
            return
        ask_seq[0] += 1
        rp = s["rp"] = {"q": ask_seq[0], "w": 1, "m": ""}
        tp = s["tp"]
    dirty.set()

    def run():
        time.sleep(delay)
        said, out = last_said(tp), {"o": []}
        if said:
            try:
                # hooks off: this call must not show up on the deck as an agent of its own
                r = subprocess.run([CLAUDE, "-p", "--model", "haiku", "--no-session-persistence", "--tools", "",
                                    "--settings", '{"disableAllHooks":true}', "--system-prompt", REPLY_SYSTEM,
                                    said[-3000:]], capture_output=True, text=True, timeout=45, cwd=RUN_DIR)
                raw = r.stdout.strip()
                got = json.loads(raw[raw.find("{"):raw.rfind("}") + 1])
                out["m"] = ascii_only(" ".join(str(got.get("said", "")).split()), 120)
                out["o"] = [ascii_only(str(o), 30) for o in got.get("replies") or [] if str(o).strip()][:3]
            except Exception as e:
                log("reply suggestions failed:", e)
        with lock:
            live = sessions.get(s["sid"])
            if live and live.get("rp") is rp:  # nothing happened in that terminal meanwhile
                ask_seq[0] += 1  # a new number, or the deck keeps "SUGGESTING REPLIES..." drawn
                live["rp"] = {**out, "q": ask_seq[0]}
        log("suggested replies for", s["n"], out["o"])
        dirty.set()

    threading.Thread(target=run, daemon=True).start()


def input_state(term):
    """"empty", "typed" or "busy". A draft can sit in two places: Orca's composer ("draft", not on
    screen) or Claude Code's own input box, whose grey placeholder reads as 'Try "..."'."""
    t = orca("terminal", "read", "--terminal", term, "--screen", "--limit", "60")["terminal"]
    lines = t["tail"]
    text = "\n".join(lines)
    if "esc to interrupt" in text or "Esc to cancel" in text:
        return "busy"
    if (t.get("draft") or "").strip():
        return "typed"
    box = [l.strip() for l in lines if l.strip().startswith("\u276f")]  # the input box's prompt mark
    if not box:
        return "busy"
    rest = box[-1][1:].replace("\xa0", " ").strip()
    return "empty" if not rest or (rest.startswith('Try "') and rest.endswith('"')) else "typed"


def send_reply(s, qid, opt):
    rp = s["rp"]
    if not 0 <= opt < len(rp.get("o", [])):
        return log("reply: no option", opt)
    text, err = rp["o"][opt], None
    term = terminal_for(s)
    try:
        st = input_state(term) if term else None
        if not term:
            err = "No Orca terminal found for this agent. Reply on the Mac."
        elif st == "typed":
            err = "Something is typed on the Mac. Clear it or reply there."
        elif st == "busy":
            err = "Claude is busy on the Mac. Try again in a moment."
        else:
            orca("terminal", "send", "--terminal", term, "--text", text, "--enter")
    except Exception as e:
        log("reply failed:", e)
        err = "Could not type into the Mac's terminal."
    with lock:
        live = sessions.get(s["sid"])
        if not live or live.get("rp") is None or live["rp"]["q"] != qid:
            return dirty.set()
        if err:
            ask_seq[0] += 1  # a new number makes the deck redraw the panel instead of "SENDING..."
            live["rp"] = {**live["rp"], "q": ask_seq[0], "e": err}
        else:
            live["rp"] = None
            live["st"], live["d"], live["a"] = "work", "thinking...", "thinking"
            live["p"], live["t0"], live["took"] = text, time.time(), None
    log("reply", "not sent: " + err if err else "sent:", s["n"], text)
    dirty.set()


def handle_device(raw):
    line = raw.strip().decode(errors="replace")
    if not line:
        return
    if line.startswith("SNAP:"):
        return handle_snap(line)
    if line.startswith("{"):
        try:
            msg = json.loads(line)
        except ValueError:
            msg = None
        if isinstance(msg, dict) and "cmd" in msg:
            logs.append((time.time(), "<json> " + line))
            cmd = msg["cmd"]
            if cmd == "hello":
                link["fw"], link["hello_at"] = msg.get("fw"), time.time()
                watched["id"] = None  # a fresh boot shows the grid
                log("device hello, firmware build", msg.get("fw"))
                dirty.set()
            elif cmd == "focus":
                log("open on Mac:", msg.get("id"))
                threading.Thread(target=focus_terminal, args=(msg.get("id"),), daemon=True).start()
            elif cmd == "watch":
                watched["id"] = msg.get("id") or None
                if watched["id"]:
                    suggest_replies(watched["id"])
                dirty.set()
            elif cmd == "interrupt":
                threading.Thread(target=interrupt, args=(msg.get("id"),), daemon=True).start()
            elif cmd == "answer":
                threading.Thread(target=answer, args=(msg.get("id"), msg.get("q"), msg.get("o", -1)),
                                 daemon=True).start()
            elif cmd == "clear":
                with lock:
                    for k in [k for k, s in sessions.items() if s["st"] == "done"]:
                        del sessions[k]
                dirty.set()
            return
    logs.append((time.time(), line))


def handle_snap(line):
    if line.startswith("SNAP:BEGIN"):
        p = line.split()
        snap["meta"] = (int(p[1]), int(p[2]), int(p[3])) if len(p) >= 4 else (480, 480, 0)
        snap["rows"] = {}
    elif line.startswith("SNAP:END"):
        snap["done"].set()
    elif line.startswith("SNAP:ERR"):
        snap["err"] = line
        snap["done"].set()
    elif snap["rows"] is not None:
        try:
            _, y, b64 = line.split(":", 2)
            snap["rows"][int(y)] = base64.b64decode(b64)
        except Exception:
            pass


# ---------------------------------------------------------------- links
def pending_lines(st):
    """Lines to send now: queued raw lines, then the state when it changed or the heartbeat is due."""
    out = []
    while outbox:
        out.append(outbox.popleft())
    if dirty.is_set() or time.time() - st["last"] > HEARTBEAT:
        dirty.clear()
        out.append(json.dumps(snapshot(), separators=(",", ":")))
        st["last"] = time.time()
    return out


# Which USB port is the deck. deckd used to open the first usbmodem it saw, which locked out
# every other board on the Mac (their uploads failed with "port busy"). Now it only keeps a port
# that answered our ping with a hello, remembers that chip by its USB serial number (the S3's MAC,
# unique per board), and leaves any other board alone until a restart or a /resume.
ESPRESSIF_VID = 0x303A  # the deck uses the S3's native USB; Arduinos, CH340 and CP210x boards are never probed
PROBE_SECS = 5.0
DECKS_FILE = os.path.expanduser("~/.config/claude-deck/decks.json")  # {"serials": [...]}
not_decks = set()  # port keys that didn't answer hello; cleared by /resume (a flash may have made one a deck)
_ports_cache = {"at": 0.0, "ports": []}


def _usb_ports():
    """[(device, key, vid)] for USB serial ports, cached briefly (the BLE loop asks 20 times a second)."""
    if time.time() - _ports_cache["at"] > 0.5:
        out = []
        for p in list_ports.comports():
            if any(fnmatch.fnmatch(p.device, g) for g in PORT_GLOBS):
                out.append((p.device, p.serial_number or p.device, p.vid))
        _ports_cache.update(at=time.time(), ports=sorted(out))
    return _ports_cache["ports"]


def _known_decks():
    try:
        with open(DECKS_FILE) as f:
            return set(json.load(f).get("serials", []))
    except (OSError, ValueError, AttributeError):
        return set()


def _remember_deck(key):
    known = _known_decks() | {key}
    os.makedirs(os.path.dirname(DECKS_FILE), exist_ok=True)
    with open(DECKS_FILE, "w") as f:
        json.dump({"serials": sorted(known)}, f, indent=2)


def find_port():
    """The deck's USB port, only if it's a board we already know answers hello."""
    want = os.environ.get("DECK_PORT")
    if want:
        return want if os.path.exists(want) else None
    known = _known_decks()
    for dev, key, _ in _usb_ports():
        if key in known:
            return dev
    return None


def _probe(dev):
    """Open the port briefly, ping, and say whether a deck answered. Never holds the port long."""
    ser = serial.Serial()
    ser.port, ser.baudrate, ser.timeout = dev, BAUD, 0.1
    ser.dtr = False  # opening must not reset the board, deck or not
    ser.rts = False
    link["probing"] = dev
    try:
        ser.open()
        buf, t0, pinged = b"", time.time(), 0.0
        while time.time() - t0 < PROBE_SECS and not link["released"]:
            if time.time() - pinged > 1.0:
                ser.write(b'{"t":"ping"}\n')
                pinged = time.time()
            buf = (buf + ser.read(max(1, min(ser.in_waiting, 4096))))[-8192:]
            if b'"cmd":"hello"' in buf:
                return True
        return False
    except (serial.SerialException, OSError):
        return False
    finally:
        try:
            ser.close()
        except Exception:
            pass
        link["probing"] = None


def find_new_deck():
    """Probe Espressif ports we haven't ruled out. Returns the deck's port or None."""
    known = _known_decks()
    for dev, key, vid in _usb_ports():
        if key in known or key in not_decks or vid != ESPRESSIF_VID or link["released"]:
            continue
        if _probe(dev):
            _remember_deck(key)
            log("found the deck on", dev, f"(USB serial {key}, remembered)")
            return dev
        if not link["released"]:
            not_decks.add(key)
            log("not a deck, leaving it alone:", dev, f"(USB serial {key})")
    return None


def serial_loop():
    waiting_logged = False
    while True:
        if link["released"]:
            time.sleep(0.2)
            continue
        port = find_port() or find_new_deck()
        if not port:
            if not waiting_logged:
                log("waiting for the screen on USB...")
                waiting_logged = True
            time.sleep(1)
            continue
        waiting_logged = False
        ser = None
        try:
            ser = serial.Serial()
            ser.port, ser.baudrate, ser.timeout = port, BAUD, 0.02
            ser.dtr = False  # don't reset the ESP32 when opening the port
            ser.rts = False
            ser.open()
            link.update(via="usb", port=port, connected=True)
            log("connected", port)
            ser.write(b'{"t":"ping"}\n')
            buf, st = b"", {"last": 0.0}
            dirty.set()
            while not link["released"]:
                for line in pending_lines(st):
                    ser.write(line.encode() + b"\n")
                chunk = ser.read(max(1, min(ser.in_waiting, 65536)))
                if chunk:
                    buf += chunk
                    while b"\n" in buf:
                        line, buf = buf.split(b"\n", 1)
                        handle_device(line)
                    if len(buf) > 65536:
                        buf = b""
        except (serial.SerialException, OSError) as e:
            log("disconnected:", e)
            time.sleep(1)
        finally:
            if link["via"] == "usb":
                link["connected"] = False
            if ser is not None:
                try:
                    ser.close()
                except Exception:
                    pass
            if link["released"]:
                log("serial port released (flashing?)")


def ble_loop():
    try:
        import bleak  # noqa: F401
    except ImportError:
        return log("bleak not installed (tools/deck bridge deps): Bluetooth off, USB only")
    asyncio.run(ble_main())


async def ble_main():
    from bleak import BleakClient, BleakScanner
    waiting_logged = False
    while True:
        if link["released"] or find_port():
            waiting_logged = False
            await asyncio.sleep(1)
            continue
        try:
            dev = await BleakScanner.find_device_by_filter(
                lambda d, ad: NUS_SERVICE in [u.lower() for u in ad.service_uuids], timeout=5)
        except Exception as e:  # Bluetooth off, or macOS denied the permission
            log("bluetooth unavailable:", e)
            await asyncio.sleep(10)
            continue
        if not dev:
            if not waiting_logged:
                log("waiting for the screen on Bluetooth...")
                waiting_logged = True
            continue
        waiting_logged = False
        buf = bytearray()

        def on_notify(_, data):
            buf.extend(data)
            while b"\n" in buf:
                i = buf.index(b"\n")
                handle_device(bytes(buf[:i]))
                del buf[: i + 1]
            if len(buf) > 65536:
                buf.clear()

        try:
            async with BleakClient(dev) as client:
                await client.start_notify(NUS_TX, on_notify)
                rx = client.services.get_characteristic(NUS_RX)
                size = max(20, rx.max_write_without_response_size)

                async def send(line):
                    data = line.encode() + b"\n"
                    for i in range(0, len(data), size):
                        await client.write_gatt_char(rx, data[i : i + size], response=False)

                # USB may have come up while this was scanning (the first-run probe takes a few
                # seconds): don't take over the link from it
                if find_port() or (link["via"] == "usb" and link["connected"]):
                    continue
                link.update(via="ble", port=f"ble:{dev.name or dev.address}", connected=True)
                log("connected over Bluetooth", dev.name, f"(write size {size})")
                await send('{"t":"ping"}')
                st = {"last": 0.0}
                dirty.set()
                while client.is_connected and not link["released"] and not find_port():
                    for line in pending_lines(st):
                        await send(line)
                    await asyncio.sleep(0.05)
                if find_port():
                    log("USB is back, leaving Bluetooth")
        except Exception as e:
            log("bluetooth disconnected:", e)
            await asyncio.sleep(1)
        finally:
            # USB can take over while this was connecting: don't mark its link down
            if link["via"] == "ble":
                link["connected"] = False


# -------------------------------------------------------------------- http
class Handler(BaseHTTPRequestHandler):
    def _json(self, obj, code=200):
        body = json.dumps(obj, indent=2).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(body)

    def _body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n) if n else b""

    def do_GET(self):
        u = urlparse(self.path)
        if u.path == "/status":
            return self._json({**link, "fixture": fixture["state"] is not None,
                               "sessions": len(sessions), "terminal_app": TERMINAL_APP})
        if u.path == "/logs":
            n = int(parse_qs(u.query).get("n", ["200"])[0])
            since = float(parse_qs(u.query).get("since", ["0"])[0])
            lines = [f"{time.strftime('%H:%M:%S', time.localtime(t))} {s}" for t, s in logs if t >= since]
            body = ("\n".join(lines[-n:]) + "\n").encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.end_headers()
            return self.wfile.write(body)
        return self._json(snapshot())

    def do_POST(self):
        u = urlparse(self.path)
        body = self._body()
        try:
            if u.path == "/event":
                on_event(json.loads(body or b"{}"), self.headers.get("X-Orca-Terminal") or None)
                self.send_response(204)
                return self.end_headers()
            if u.path == "/send":
                line = body.decode().strip()
                json.loads(line)  # validate
                outbox.append(line)
                return self._json({"queued": line})
            if u.path == "/fixture":
                fixture["state"] = json.loads(body)
                dirty.set()
                return self._json({"fixture": "on"})
            if u.path == "/release":
                link["released"] = True
                for _ in range(50):  # a probe gives the port back within 0.1 s of this
                    if not link["connected"] and not link["probing"]:
                        break
                    time.sleep(0.05)
                return self._json({"released": True, "connected": link["connected"]})
            if u.path == "/resume":
                link["released"] = False
                not_decks.clear()  # whoever paused us may have just flashed the deck firmware
                return self._json({"released": False})
            if u.path == "/snap":
                return self._snap(parse_qs(u.query))
        except Exception as e:
            return self._json({"error": str(e)}, 400)
        self._json({"error": "unknown path"}, 404)

    def do_DELETE(self):
        if urlparse(self.path).path == "/fixture":
            fixture["state"] = None
            dirty.set()
            return self._json({"fixture": "off"})
        self._json({"error": "unknown path"}, 404)

    def _snap(self, q):
        if not link["connected"]:
            return self._json({"error": "device not connected"}, 503)
        if link["via"] != "usb":
            return self._json({"error": "snap needs the USB cable (Bluetooth link)"}, 503)
        out = q.get("out", [os.path.join(RUN_DIR, f"snap-{int(time.time())}.png")])[0]
        snap.update(rows=None, meta=None, err=None)
        snap["done"].clear()
        outbox.append('{"t":"snap"}')
        if not snap["done"].wait(30):
            return self._json({"error": "timeout waiting for SNAP:END"}, 504)
        if snap["err"]:
            return self._json({"error": snap["err"]}, 500)
        w, h, rot = snap["meta"]
        os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
        write_png(out, w, h, snap["rows"], rot)
        return self._json({"png": os.path.abspath(out), "rows": len(snap["rows"]), "w": w, "h": h})

    def log_message(self, *a):
        pass


# --------------------------------------------------------------------- demo
def demo_loop():
    fake = [("a1", "/x/lamp-firmware"), ("b2", "/x/portfolio-site"), ("c3", "/x/agents-deck")]
    tools = ["Read", "Edit", "Bash", "Grep", "WebSearch"]
    for sid, cwd in fake:
        on_event({"session_id": sid, "cwd": cwd, "hook_event_name": "SessionStart"})
    i = 0
    while True:
        time.sleep(2.5)
        i += 1
        on_event({"session_id": "a1", "cwd": fake[0][1], "hook_event_name": "PreToolUse",
                  "tool_name": tools[i % len(tools)]})
        if i % 6 == 3:
            on_event({"session_id": "b2", "cwd": fake[1][1], "hook_event_name": "Notification",
                      "message": "Claude needs your permission to use Bash"})
        if i % 6 == 5:
            on_event({"session_id": "b2", "cwd": fake[1][1], "hook_event_name": "PostToolUse",
                      "tool_name": "Bash"})
        if i % 8 == 0:
            on_event({"session_id": "c3", "cwd": fake[2][1], "hook_event_name": "Stop"})
        if i % 8 == 4:
            on_event({"session_id": "c3", "cwd": fake[2][1], "hook_event_name": "UserPromptSubmit"})


if __name__ == "__main__":
    os.makedirs(RUN_DIR, exist_ok=True)
    threading.Thread(target=serial_loop, daemon=True).start()
    threading.Thread(target=ble_loop, daemon=True).start()
    threading.Thread(target=usage_loop, daemon=True).start()
    if "--demo" in sys.argv:
        threading.Thread(target=demo_loop, daemon=True).start()
        log("demo mode")
    log(f"listening on http://127.0.0.1:{HTTP_PORT}, open on Mac -> {TERMINAL_APP}")
    if not HAS_ORCA:
        log("no Orca CLI: answer, reply and interrupt buttons are off (watch-only)")
    ThreadingHTTPServer(("127.0.0.1", HTTP_PORT), Handler).serve_forever()
