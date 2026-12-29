# SPDX-License-Identifier: MPL-2.0
"""The nu commands."""
import argparse
import datetime
import json
import os
from pathlib import Path
import shlex
import shutil
import sys
import time

from . import events, game as games, manifest, plan as plans, source
from .errors import (GAME, NOT_BUILT, OK, PREREQUISITE, REFUSED, UNKNOWN, USAGE, NuError,
                     step_code)
from .runner import build_lock, check_disk, read_json, run_logged, tree_digest, write_json
from .safety import nu_home, output_folder, refuse_keys

FLOOR_GB = 10


class Parser(argparse.ArgumentParser):
    def error(self, message):
        raise NuError(USAGE, f"{self.prog}: {message}")


def parser():
    p = Parser(prog="nu", description="Build NativeU titles from your own dump.")
    sub = p.add_subparsers(dest="command", required=True, parser_class=Parser)
    s = sub.add_parser("titles", help="supported titles, targets and level")
    s.add_argument("--json", action="store_true")
    s = sub.add_parser("inspect", help="what the dump is")
    s.add_argument("--game", required=True)
    s.add_argument("--update", action="append", default=[])
    s.add_argument("--json", action="store_true")
    for name, text in (("plan", "the steps and their commands; runs no build"), ("build", "build a title")):
        s = sub.add_parser(name, help=text)
        s.add_argument("title", nargs="?")
        s.add_argument("--target", required=True, choices=("mac", "switch", "both"))
        s.add_argument("--game", help="your dump (default: the one used last for this title)")
        s.add_argument("--update", action="append", help="extracted Wii U update folder")
        s.add_argument("--out", help="folder for the app, under NU_HOME")
        s.add_argument("--allow-unknown", action="store_true",
                       help="build a version nobody has proven; marked in the result")
        s.add_argument("--jobs", type=int)
        if name == "plan":
            s.add_argument("--json", action="store_true")
        else:
            s.add_argument("--events", action="store_true", help="JSON lines on stdout")
            s.add_argument("--dry-run", action="store_true")
            which = s.add_mutually_exclusive_group()
            which.add_argument("--step", choices=plans.ORDER, help="run only this step")
            which.add_argument("--from", dest="from_step", choices=plans.ORDER,
                               help="redo this step and the ones after it")
            s.add_argument("--floor-gb", type=float, default=FLOOR_GB)
    s = sub.add_parser("run", help="print how to launch what was built (nu does not launch yet)")
    s.add_argument("title")
    s.add_argument("--target", required=True, choices=("mac",))
    s.add_argument("--events", action="store_true")
    s = sub.add_parser("status", help="last result, artefacts, what a rebuild would redo")
    s.add_argument("title")
    s.add_argument("--json", action="store_true")
    s = sub.add_parser("clean", help="remove what nu built for a title")
    s.add_argument("title")
    s.add_argument("--target", choices=("mac",))
    s.add_argument("--dry-run", action="store_true")
    return p


def lookup(titles, name):
    if name not in titles:
        raise NuError(USAGE, f"Unknown title {name}; `nu titles` lists them")
    return titles[name]


def refuse_hidden(title, target):
    for name, reason in title.hidden.items():
        if target in (name, "both"):
            raise NuError(USAGE, f"The {name} target of {title.name} is disabled: {reason}")


def saved(home):
    return read_json(home / "settings.json") or {}


class Request:
    """What plan and build share: the title, the checked paths, the output place."""

    def __init__(self, args):
        self.args = args
        if args.title and args.target != "mac":
            refuse_hidden(lookup(manifest.load_all(), args.title), args.target)
        if args.target != "mac":
            raise NuError(USAGE, f"The {args.target} target is not available yet; only mac")
        self.home = nu_home()
        self.repo = source.repo_root()
        self.out = output_folder(args.out, self.home) if args.out else None
        self.titles = manifest.load_all()
        self.title = lookup(self.titles, args.title) if args.title else None
        game, updates = args.game, args.update
        if not game and self.title:
            last = saved(self.home).get(self.title.name, {})
            game, updates = last.get("game"), updates or last.get("update")
        if not game:
            raise NuError(USAGE, "Name your dump with --game PATH")
        self.paths = games.check_paths(game, updates or ())

    def inspect(self):
        found = games.inspect(self.repo, *self.paths)
        if self.title is None:
            matches = [t for t in self.titles.values()
                       if t.platform == found.platform and games.match_known(t, found)]
            if len(matches) != 1:
                raise NuError(USAGE, "This dump does not match exactly one title; name it")
            self.title = matches[0]
        known = games.match_known(self.title, found)
        if known is False and not self.args.allow_unknown:
            hint = (" It needs the base game and its update: add --update FOLDER."
                    if self.title.needs_update() and not found.updates else "")
            raise NuError(UNKNOWN, f"Not a known version of {self.title.name}.{hint} "
                                   "--allow-unknown builds it as a bring-up build.")
        return found, known

    def plan(self, found, known):
        return plans.make(self.title, self.args.target, found, known, self.repo, self.home,
                          out=self.out, jobs=self.args.jobs)


def print_plan(plan, as_json=False, stream=None):
    stream = stream or sys.stdout
    if as_json:
        print(json.dumps(plan.as_dict(), indent=2), file=stream)
        return
    print(f"# {plan.title.name} ({plan.target}), known version: "
          f"{ {True: 'yes', False: 'NO', None: 'checked after the build'}[plan.known] }", file=stream)
    if plan.dirty:
        print("# uncommitted changes in the repository are NOT built", file=stream)
    for step in plan.steps:
        estimate = f", last time {step['estimate_s']} s" if step["estimate_s"] else ""
        covers = f", covers {' '.join(step['covers'])}" if "covers" in step else ""
        print(f"# {step['id']}{covers}{estimate}\n(cd {shlex.quote(step['cwd'])} && "
              f"{shlex.join(step['argv'])})", file=stream)


class Build:
    def __init__(self, request, emitter):
        self.request = request
        self.args = request.args
        self.out = emitter
        self.secs = {}
        self.current = None

    def selected(self, step):
        return not self.args.step or self.args.step == step

    def forced(self, step):
        if self.args.from_step:
            return plans.ORDER.index(step) >= plans.ORDER.index(self.args.from_step)
        return self.args.step == step

    def run(self):
        request = self.request
        self.out.emit("plan", steps=list(plans.ORDER))
        with build_lock(request.home, f"build {self.args.title or ''} {self.args.target}".strip()):
            self.begin("inspect")
            found, known = request.inspect()
            plan = request.plan(found, known)
            self.plan = plan
            self.base = plans.title_home(request.home, plan.title, plan.target)
            self.end("inspect")
            if plan.dirty:
                self.out.emit("note", msg="Uncommitted changes in the repository are not built")
            write_json(self.base / "plan.json", plan.as_dict())
            try:
                if self.selected("source"):
                    self.source()
                if self.selected("package"):
                    self.package()
                artefacts, known = [], plan.known
                if self.selected("verify"):
                    artefacts, known = self.verify()
            except NuError as exc:
                self.record(exc.code, [], plan.known)
                raise
            self.record(OK, artefacts, known)
            self.remember()
        self.out.emit("result", code=OK, artefacts=artefacts, known=known,
                      next=f"open {shlex.quote(str(plan.app))}" if artefacts else None)
        return OK

    def begin(self, step, log=None):
        check_disk(self.request.home, self.args.floor_gb)
        self.current = (step, time.monotonic())
        self.out.emit("step", id=step, state="run", log=str(log) if log else None)

    def end(self, step, state="done", cache="miss", log=None):
        secs = round(time.monotonic() - self.current[1])
        if cache == "miss" and state == "done":
            self.secs[step] = secs
        self.out.emit("step", id=step, state=state, secs=secs, cache=cache,
                      log=str(log) if log else None)

    def fail(self, step, message, log=None):
        self.end(step, state="failed", log=log)
        raise NuError(step_code(step), message)

    def child(self, step, argv, cwd, log):
        def count(n, of):
            self.out.emit("step", id=step, state="run", n=n, of=of, log=str(log))
        try:
            code = run_logged(argv, cwd, log, on_count=count)
        except OSError as exc:
            self.fail(step, f"{step} could not start: {exc}", log)
        if code:
            self.fail(step, f"{step} failed with exit code {code}; log {log}", log)

    def mark(self, step, **extra):
        write_json(self.base / "steps" / f"{step}.json", {"key": self.plan.step(step)["key"], **extra})

    def cached(self, step):
        state = read_json(self.base / "steps" / f"{step}.json") or {}
        return state if state.get("key") == self.plan.step(step)["key"] else None

    def source(self):
        home, tree = self.request.home, self.plan.tree
        self.begin("source")
        hit = source.ready(home, tree) and not self.forced("source")
        if not hit:
            if self.forced("source"):
                shutil.rmtree(source.source_dir(home, tree), ignore_errors=True)
            try:
                source.export(self.request.repo, home, tree)
            except Exception as exc:  # any failure here is this step's failure
                self.fail("source", f"Could not make the work copy: {exc}")
        self.mark("source")
        self.end("source", cache="hit" if hit else "miss")

    def package(self):
        plan = self.plan
        step = plan.step("package")
        log = self.base / "steps/package.log"
        if not source.ready(self.request.home, plan.tree):
            raise NuError(USAGE, "The source step has not run for this version; build without --step")
        state = self.cached("package")
        if (state and not self.forced("package") and plan.app.is_dir()
                and tree_digest(plan.app) == state.get("sha256")):
            self.begin("package", log)
            self.end("package", cache="hit", log=log)
            return
        missing = plans.missing_tools(step["needs"])
        if missing:
            raise NuError(PREREQUISITE, f"Missing tools on PATH: {', '.join(missing)}")
        self.begin("package", log)
        (self.base / "steps/package.json").unlink(missing_ok=True)
        if plan.app.exists():
            previous = plan.app.with_name(plan.app.stem + ".prev.app")
            shutil.rmtree(previous, ignore_errors=True)
            plan.app.replace(previous)
        self.child("package", step["argv"], step["cwd"], log)
        if not plan.app.is_dir():
            self.fail("package", "The builder finished without making the app", log)
        self.mark("package", sha256=tree_digest(plan.app))
        self.end("package", log=log)

    def verify(self):
        plan = self.plan
        log = self.base / "steps/verify.log"
        package_log = self.base / "steps/package.log"
        self.begin("verify", log)
        launch = plan.app / "Contents/MacOS/Launch"
        if not (launch.is_file() and os.access(launch, os.X_OK)):
            self.fail("verify", f"{plan.app} has no launcher")
        if shutil.which("codesign"):
            self.child("verify", plan.step("verify")["argv"], plan.step("verify")["cwd"], log)
        known = plan.known
        if known is None:
            text = package_log.read_text(errors="replace") if package_log.is_file() else ""
            seen = games.parse_inspect(f"{plan.game.platform} builder selected\n{text}",
                                       games.Game(plan.game.path))
            known = games.match_known(plan.title, seen)
            if known is False and not self.args.allow_unknown:
                self.end("verify", state="failed")
                raise NuError(UNKNOWN, f"The app was built from a version of {plan.title.name} "
                                       "that is not the known one")
        artefacts = [{"kind": "app", "path": str(plan.app), "sha256": tree_digest(plan.app)}]
        self.mark("verify")
        self.end("verify", log=log)
        return artefacts, known

    def record(self, code, artefacts, known):
        plan = self.plan
        old = read_json(self.base / "result.json") or {}
        write_json(self.base / "result.json", {
            "code": code, "known": known, "allow_unknown": self.args.allow_unknown,
            "tree": plan.tree, "commit": plan.commit, "dirty": plan.dirty,
            "words": plan.step("package")["words"], "inputs": plan.step("package")["inputs"],
            "artefacts": artefacts, "secs": {**old.get("secs", {}), **self.secs},
            "time": datetime.datetime.now().isoformat(timespec="seconds")})

    def remember(self):
        home, game = self.request.home, self.plan.game
        settings = saved(home)
        entry = {"game": str(game.path)}
        if game.updates:
            entry["update"] = [str(u) for u in game.updates]
        settings[self.plan.title.name] = entry
        write_json(home / "settings.json", settings)


def cmd_titles(args):
    rows = [{"name": t.name, "platform": t.platform,
             "targets": {k: v.level for k, v in t.targets.items()},
             "known": [k["label"] for k in t.known]} for t in manifest.load_all().values()]
    if args.json:
        print(json.dumps(rows, indent=2))
    else:
        for r in rows:
            targets = ", ".join(f"{k}: {v}" for k, v in r["targets"].items())
            print(f"{r['name']:<18} {r['platform']:<5} {targets:<14} {'; '.join(r['known'])}")
    return OK


def cmd_inspect(args):
    repo = source.repo_root()
    found = games.inspect(repo, args.game, args.update)
    matches = {t.name: games.match_known(t, found) for t in manifest.load_all().values()
               if t.platform == found.platform}
    known = [name for name, value in matches.items() if value]
    if args.json:
        print(json.dumps({"platform": found.platform, "rpx_sha256": found.digest,
                          "disc_id": found.disc_id, "revision": found.revision,
                          "dol_sha256": found.dol_sha256, "titles": known}, indent=2))
    else:
        print(found.text.strip())
        print("Known title: " + (", ".join(known) or "none that can be told without building"))
    return OK


def cmd_plan(args):
    request = Request(args)
    print_plan(request.plan(*request.inspect()), args.json)
    return OK


def cmd_build(args, emitter):
    request = Request(args)
    if args.dry_run:
        plan = request.plan(*request.inspect())
        if args.events:
            emitter.emit("plan", steps=list(plans.ORDER))
            for step in plan.steps:
                emitter.emit("note", msg=f"{step['id']}: {shlex.join(step['argv'])}")
            emitter.emit("result", code=OK)
        else:
            print_plan(plan)
        return OK
    return Build(request, emitter).run()


def launch_argv(app):
    """The Mac player: the app's own launcher, run directly so a later phase can watch and stop it."""
    return [str(Path(app) / "Contents/MacOS/Launch")]


def cmd_run(args, emitter):
    """Plan only: check what was built and print the command. Nothing is started."""
    home = nu_home()
    title = lookup(manifest.load_all(), args.title)
    result = read_json(plans.title_home(home, title, args.target) / "result.json") or {}
    built = [a for a in result.get("artefacts", []) if a["kind"] == "app"]
    if result.get("code") != OK or not built:
        raise NuError(NOT_BUILT, f"{title.name} has no finished {args.target} build; run nu build first")
    app = refuse_keys(built[0]["path"])
    if not app.is_relative_to(home):
        raise NuError(REFUSED, f"Refused: the recorded app {app} is outside NU_HOME")
    if not app.is_dir() or tree_digest(app) != built[0]["sha256"]:
        raise NuError(NOT_BUILT, f"{app} is missing or changed since it was built; build again")
    command = shlex.join(launch_argv(app))
    emitter.emit("note", msg="Not launched: nu does not start the player yet")
    emitter.emit("result", code=OK, artefacts=built, known=result.get("known"), next=command)
    return OK


def cmd_status(args):
    home = nu_home()
    title = lookup(manifest.load_all(), args.title)
    report = {"title": title.name, "targets": {}}
    for target in title.targets:
        base = plans.title_home(home, title, target)
        result = read_json(base / "result.json")
        if not result:
            report["targets"][target] = {"built": False}
            continue
        artefacts = []
        for a in result.get("artefacts", []):
            path = Path(a["path"])
            state = ("missing" if not path.is_dir()
                     else "ok" if tree_digest(path) == a["sha256"] else "changed")
            artefacts.append({**a, "state": state})
        row = {"built": True, "code": result["code"], "time": result["time"], "known": result["known"],
               "commit": result["commit"], "artefacts": artefacts}
        last = saved(home).get(title.name)
        try:
            if not last:
                raise NuError(GAME, "no dump remembered")
            repo = source.repo_root()
            found = games.inspect(repo, last["game"], last.get("update", ()))
            plan = plans.make(title, target, found, games.match_known(title, found), repo, home)
            redo = []
            for step in plan.steps:
                state = read_json(base / "steps" / f"{step['id']}.json") or {}
                if step["id"] == "source" and not source.ready(home, plan.tree):
                    redo.append("source")
                elif step["id"] == "package" and (
                        state.get("key") != step["key"] or any(a["state"] != "ok" for a in artefacts)):
                    redo += ["package", "verify"]
            row["would_redo"] = redo
        except NuError as exc:
            row["would_redo_unknown"] = str(exc)
        report["targets"][target] = row
    if args.json:
        print(json.dumps(report, indent=2))
        return OK
    for target, row in report["targets"].items():
        if not row["built"]:
            print(f"{title.name} {target}: not built")
            continue
        print(f"{title.name} {target}: exit {row['code']} at {row['time']}, known {row['known']}")
        for a in row["artefacts"]:
            print(f"  {a['kind']} {a['state']} {a['path']}\n  sha256 {a['sha256']}")
        redo = row.get("would_redo")
        print("  rebuild: " + (" ".join(redo) or "nothing to do" if redo is not None
                              else "unknown, " + row["would_redo_unknown"]))
    return OK


def clean_list(home, title, target):
    """Our folders for this title, and work copies no other result uses."""
    base = home / "titles" / title.name
    gone = [base / target] if target else [base]
    gone = [p for p in gone if p.exists()]
    kept = set()
    for record in home.glob("titles/*/*/result.json"):
        if not any(record.is_relative_to(p) for p in gone):
            kept.add((read_json(record) or {}).get("tree"))
    trees = [p for p in sorted(home.glob("work/src/*")) if p.name.removesuffix(".partial") not in kept]
    return gone + trees


def cmd_clean(args):
    home = nu_home()
    title = lookup(manifest.load_all(), args.title)
    with build_lock(home, f"clean {title.name}"):
        items = clean_list(home, title, args.target)
        for path in items:
            if not path.resolve().is_relative_to(home):
                raise NuError(USAGE, f"{path} leads outside NU_HOME; remove it by hand")
        for path in items:
            print(("would remove " if args.dry_run else "removing ") + str(path))
        if not args.dry_run:
            for path in items:
                shutil.rmtree(path)
    if not items:
        print("Nothing to remove")
    return OK


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    emitter = events.Emitter("--events" in argv)
    os.umask(0o077)
    try:
        args = parser().parse_args(argv)
        if args.command == "build":
            return cmd_build(args, emitter)
        if args.command == "run":
            return cmd_run(args, emitter)
        return {"titles": cmd_titles, "inspect": cmd_inspect, "plan": cmd_plan,
                "status": cmd_status, "clean": cmd_clean}[args.command](args)
    except NuError as exc:
        if emitter.as_json:
            emitter.emit("result", code=exc.code, message=str(exc))
        else:
            print(f"nu: {exc}", file=sys.stderr)
        return exc.code
