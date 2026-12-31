#!/usr/bin/env python3
"""Puts "NativeU - <Game>" on a built Wii app: the bundle's names and the title its launcher gives the console.

    brand_app.py <App.app> <configs/<title>/title.toml>

The bundle, executable and data folder keep their names. A WII_RECOMP_WINDOW_TITLE the player sets still wins.
"""
import argparse
import plistlib
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "tools"))
import window_title  # noqa: E402

VARIABLE = "WII_RECOMP_WINDOW_TITLE"


def launcher_with_title(text, title):
    """The launcher with one line exporting the title, before it starts the console."""
    lines = [line for line in text.splitlines(keepends=True)
             if not re.search(rf"\bexport {VARIABLE}=", line)]
    starts = [i for i, line in enumerate(lines) if line.startswith("exec ")]
    if not starts:
        raise ValueError("The launcher has no exec line")
    lines.insert(starts[-1], window_title.shell_default_export(VARIABLE, title) + "\n")
    return "".join(lines)


def brand(app, profile):
    name = window_title.profile_name(Path(profile).read_text())
    if not name:
        raise ValueError(f"No display_name in {profile}")
    title = window_title.format_title(name)
    contents = Path(app) / "Contents"
    launch = contents / "MacOS/Launch"
    script = launcher_with_title(launch.read_text(), title)  # Before anything is written.
    plist_path = contents / "Info.plist"
    plist = plistlib.loads(plist_path.read_bytes())
    plist.update(CFBundleName=title, CFBundleDisplayName=title)
    plist_path.write_bytes(plistlib.dumps(plist))
    launch.write_text(script)
    return title


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("app", type=Path)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--no-sign", action="store_true", help="leave the bundle unsigned")
    args = parser.parse_args(argv)
    title = brand(args.app, args.profile)
    if not args.no_sign:
        subprocess.run(["codesign", "--force", "-s", "-", str(args.app)], check=True)
        subprocess.run(["codesign", "--verify", "--deep", "--strict", str(args.app)], check=True)
    print(title)


if __name__ == "__main__":
    main()
