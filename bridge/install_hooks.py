#!/usr/bin/env python3
"""
Adds the deck hooks to ~/.claude/settings.json (backs it up first).
Safe to run twice: it won't duplicate entries. Remove with --uninstall.
"""
import json
import pathlib
import shutil
import sys
import time

SETTINGS = pathlib.Path.home() / ".claude" / "settings.json"
# The Orca terminal handle lets the deck jump to this agent's tab and interrupt it
CMD = ('curl -s -m 1 -X POST -H "X-Orca-Terminal: ${ORCA_TERMINAL_HANDLE:-}" --data-binary @- '
       "http://127.0.0.1:7777/event >/dev/null 2>&1 || true")
TAG = "127.0.0.1:7777/event"
EVENTS = {  # event -> needs a tool matcher
    "SessionStart": False, "UserPromptSubmit": False, "PreToolUse": True, "PostToolUse": True,
    "Notification": False, "PermissionRequest": True, "Stop": False, "SubagentStop": False, "SessionEnd": False,
}


def strip_ours(groups):
    out = []
    for g in groups:
        hooks = [h for h in g.get("hooks", []) if TAG not in h.get("command", "")]
        if hooks:
            out.append({**g, "hooks": hooks})
    return out


def main():
    data = json.loads(SETTINGS.read_text()) if SETTINGS.exists() else {}
    if SETTINGS.exists():
        backup = SETTINGS.with_suffix(f".json.bak-{time.strftime('%Y%m%d-%H%M%S')}")
        shutil.copy(SETTINGS, backup)
        print("backup:", backup)
    hooks = data.setdefault("hooks", {})
    for ev, tool in EVENTS.items():
        groups = strip_ours(hooks.get(ev, []))
        if "--uninstall" not in sys.argv:
            g = {"hooks": [{"type": "command", "command": CMD}]}
            if tool:
                g = {"matcher": "*", **g}
            groups.append(g)
        if groups:
            hooks[ev] = groups
        else:
            hooks.pop(ev, None)
    SETTINGS.parent.mkdir(parents=True, exist_ok=True)
    SETTINGS.write_text(json.dumps(data, indent=2) + "\n")
    print(("removed" if "--uninstall" in sys.argv else "installed"), "deck hooks in", SETTINGS)


if __name__ == "__main__":
    main()
