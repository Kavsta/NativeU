# SPDX-License-Identifier: MPL-2.0
"""The --events stream: one JSON object per line. Fields are only ever added."""
import json
import sys

VERSION = 1
# event -> (required fields, optional fields). "v" and "ev" are always present.
SCHEMA = {
    "plan": (("steps",), ()),
    "step": (("id", "state"), ("n", "of", "log", "secs", "cache")),
    "note": (("msg",), ()),
    "result": (("code",), ("message", "artefacts", "known", "next")),
    # Reserved for the player: nu does not launch yet, so nothing emits these.
    "run.start": (("title", "argv", "cwd"), ()),
    "run.exit": (("code",), ("secs",)),
}
STATES = ("run", "done", "failed")
CACHE = ("hit", "miss")


def validate(event):
    """Raise ValueError when an event does not match the schema."""
    if event.get("v") != VERSION or event.get("ev") not in SCHEMA:
        raise ValueError(f"bad event header: {event}")
    required, optional = SCHEMA[event["ev"]]
    fields = set(event) - {"v", "ev"}
    if not set(required) <= fields <= set(required) | set(optional):
        raise ValueError(f"bad fields for {event['ev']}: {sorted(fields)}")
    if "state" in event and event["state"] not in STATES:
        raise ValueError(f"bad state {event['state']}")
    if "cache" in event and event["cache"] not in CACHE:
        raise ValueError(f"bad cache {event['cache']}")


class Emitter:
    """JSON lines with --events, plain lines for a person without."""

    def __init__(self, as_json, stream=None):
        self.as_json = as_json
        self.stream = stream or sys.stdout

    def emit(self, ev, **fields):
        event = {"v": VERSION, "ev": ev, **{k: v for k, v in fields.items() if v is not None}}
        validate(event)
        if self.as_json:
            line = json.dumps(event, separators=(",", ":"))
        else:
            line = self.plain(event)
        if line:
            print(line, file=self.stream, flush=True)

    @staticmethod
    def plain(e):
        if e["ev"] == "plan":
            return "steps: " + " ".join(e["steps"])
        if e["ev"] == "note":
            return "note: " + e["msg"]
        if e["ev"] == "run.start":
            return "launch: " + " ".join(e["argv"])
        if e["ev"] == "run.exit":
            return f"player ended: {e['code']}"
        if e["ev"] == "step":
            if "n" in e:
                return f"{e['id']}: {e['n']}/{e['of']}"
            extra = " (cached)" if e.get("cache") == "hit" else ""
            log = f"  log {e['log']}" if e["state"] == "failed" and "log" in e else ""
            return f"{e['id']}: {e['state']}{extra}{log}"
        lines = [] if e["code"] == 0 else [f"stopped ({e['code']}): {e.get('message', '')}"]
        lines += [f"{a['kind']}: {a['path']}" for a in e.get("artefacts", [])]
        if e.get("next"):
            lines.append("next: " + e["next"])
        return "\n".join(lines)
