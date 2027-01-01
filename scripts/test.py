#!/usr/bin/env python3
"""Runs the tests of all plugins in parallel and prints one table.

    python scripts/test.py                        everything in build/
    python scripts/test.py Prism Epoch            some plugins
    python scripts/test.py Prism --only pitch,cpu some sections (see --list)
    python scripts/test.py --formats              also Steinberg's validator, our VST3 / VST2 host checks and the editor in a real window
    python scripts/test.py --list                 what there is

A test program that uses sections (tools/testkit/testkit.h) is cut into its sections, and the sections with many
items into several parts, each running in a process of its own. CPU benchmarks ("exclusive" sections) run at the
end, one after the other. Older tests without sections run in one piece.

A run fails if a check fails, a part crashes, hangs or stops early, a section never ran, or a test program that
CMake promised is missing. Logs: <build>/test-logs/. Python 3.8+, standard library only.
"""
import argparse
import json
import os
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

MARKER = b"@@tk-sections-v1@@"
WINDOWS = os.name == "nt"
LOG_LIMIT = 32 << 20     # a part that prints more than this runs wild (a sanitizer message per sample, for example)
PART_SECONDS = 5.0      # aim for parts of about this length once the timings are known
LEGACY = "(all)"
VST3_SECTIONS = "factory,params,state,blocks,rates,buffers,automation,midi,bypass,silence,gui,instances,threads"


class Binary:
    def __init__(self, path):
        self.path = path
        self.plugin = path.parent.parent.name
        self.name = path.name[:-4] if path.name.endswith(".exe") else path.name
        self.sectioned = MARKER in path.read_bytes()
        self.sections = []          # dicts: name, items, exclusive


class Part:
    """One process: a section (or shard i of n of it) of one test program, or a whole old-style test."""

    def __init__(self, binary, section, shard=1, shards=1, exclusive=False, cmd=None, pointer=False):
        self.binary, self.section, self.shard, self.shards = binary, section, shard, shards
        self.exclusive, self.cmd = exclusive, cmd
        self.pointer = pointer      # moves the one mouse pointer of an X display: nothing else may open windows meanwhile
        self.seconds = self.expected = 0.0
        self.checks = 0
        self.problems = []          # empty = passed
        self.notes = []
        self.tallies = []
        self.ran = False

    @property
    def title(self):
        s = f"{self.binary.name}:{self.section}"
        return s if self.shards == 1 else f"{s} [{self.shard}/{self.shards}]"

    @property
    def key(self):
        return f"{self.binary.name}:{self.section}"


def child_env():
    env = dict(os.environ)
    for k in ("TK_ONLY", "TK_SHARD", "TK_LIST"):
        env.pop(k, None)
    return env


def find_binaries(out, wanted):
    """The programs to run, and the ones CMake lists but that are not there."""
    missing, paths = [], set()
    manifests = sorted(out.glob("tests-*.txt"))
    for m in manifests:
        for line in m.read_text().split():
            p = out / line
            paths.add(p) if p.exists() else missing.append(p)
    if not manifests:
        for pattern in ("*/tests/*_test", "*/tests/*_check", "*/tests/*_guicheck"):
            paths.update(p for p in out.glob(pattern + (".exe" if WINDOWS else "")) if p.is_file())
    if wanted:
        low = {w.lower() for w in wanted}
        known = {p.parent.parent.name.lower() for p in list(paths) + missing}
        for w in sorted(low - known):
            sys.exit(f"test.py: no tests for '{w}' in {out} (there are: {', '.join(sorted(known)) or 'none'})")
        paths = {p for p in paths if p.parent.parent.name.lower() in low}
        missing = [p for p in missing if p.parent.parent.name.lower() in low]
    return [Binary(p) for p in sorted(paths)], sorted(set(missing))


def json_lines(text):
    for line in text.splitlines():
        if line.startswith("@tk {"):
            try:
                yield json.loads(line[4:])
            except ValueError:
                pass        # cut off by a crash: the missing result line is reported


def list_sections(b, timeout=60):
    if not b.sectioned:
        return None
    try:
        r = subprocess.run([str(b.path), "--list"], cwd=b.path.parent, env=child_env(), stdin=subprocess.DEVNULL, capture_output=True,
                           text=True, errors="replace", timeout=timeout)
    except subprocess.TimeoutExpired:
        return f"{b.name} --list did not finish in {timeout} s (code outside the sections?)"
    except OSError as e:
        return f"{b.name} cannot be started: {e}"
    b.sections = [x for x in json_lines(r.stdout) if x["type"] == "list"]
    if r.returncode or not b.sections:
        return f"{b.name} --list failed (exit code {r.returncode})"
    return None


def make_parts(b, only, jobs, times):
    if not b.sectioned:
        return [Part(b, LEGACY)] if not only else []
    parts = []
    for s in b.sections:
        if only and s["name"] not in only:
            continue
        n, known = 1, times.get(f"{b.name}:{s['name']}")
        if s["items"] > 1 and not s["exclusive"]:
            n = min(s["items"], jobs, 16) if known is None else max(1, min(s["items"], jobs, round(known / PART_SECONDS)))
        for i in range(1, n + 1):
            p = Part(b, s["name"], i, n, s["exclusive"])
            p.expected = (known or 5.0) / n
            parts.append(p)
    return parts


def crash_text(code):
    if WINDOWS and code & 0xC0000000 == 0xC0000000:
        names = {0xC0000005: "access violation", 0xC00000FD: "stack overflow", 0xC0000374: "heap corruption", 0xC0000409: "abort / stack smashed",
                 0xC0000135: "a DLL is missing", 0xC0000094: "integer division by zero"}
        return f"crashed: {names.get(code & 0xFFFFFFFF, hex(code & 0xFFFFFFFF))}"
    if code < 0:
        return f"crashed: signal {-code}"
    return f"exit code {code}"


def run_part(p, logs, timeout):
    if p.cmd:
        cmd = p.cmd
    elif p.section == LEGACY:
        cmd = [str(p.binary.path)]
    else:
        cmd = [str(p.binary.path), "--only", p.section]
        if p.shards > 1:
            cmd += ["--shard", f"{p.shard}/{p.shards}"]
    log = logs / p.binary.name / (p.section.strip("()") + (f".{p.shard}of{p.shards}" if p.shards > 1 else "") + ".log")
    log.parent.mkdir(parents=True, exist_ok=True)
    p.problems, p.notes, p.tallies, p.checks, p.ran = [], [], [], 0, True
    t0 = time.monotonic()
    code = None
    with open(log, "wb") as f:
        try:
            proc = subprocess.Popen(cmd, cwd=p.binary.path.parent, env=child_env(), stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT)
            try:
                while code is None:
                    try:
                        code = proc.wait(timeout=0.25)
                    except subprocess.TimeoutExpired:
                        if time.monotonic() - t0 > timeout:
                            p.problems.append(f"no end after {timeout:.0f} s, stopped")
                            break
                        if log.stat().st_size > LOG_LIMIT:
                            p.problems.append(f"wrote more than {LOG_LIMIT >> 20} MB of output, stopped")
                            break
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()
        except OSError as e:
            p.problems.append(f"cannot be started: {e}")
    p.seconds = time.monotonic() - t0
    text = log.read_text(errors="replace")
    fails = [line.strip() for line in text.splitlines() if line.lstrip().startswith(("FAIL", "[FAIL]", "testkit:"))]
    # a check that fails while a table row is being printed reports in the middle of that line
    fails += [line[line.index("FAIL ("):].strip() for line in text.splitlines()
              if "FAIL (" in line and not line.lstrip().startswith(("FAIL", "[FAIL]"))]
    if code is None or p.cmd:
        if code:
            p.problems += [crash_text(code)] + (fails if p.section == "window" else [])
        return p
    msgs = list(json_lines(text))
    done = next((m for m in msgs if m["type"] == "result"), None)
    if done:
        p.checks = done["checks"]
    if code or not done:            # (a program may print FAIL on purpose: the self-test of the detectors does)
        p.problems += fails
    if p.binary.sectioned:
        p.tallies = [m for m in msgs if m["type"] == "tally"]
        if code not in (0, 1) or not done:
            p.problems.append(crash_text(code) if code else "stopped without a result line (return before tk::finish()?)")
        elif not any(m["type"] == "section" and m["name"] == p.section and m["shard"] == p.shard and m["shards"] == p.shards for m in msgs):
            p.problems.append("the section did not run")
    if code and not p.problems:
        p.problems.append(crash_text(code))
    return p


def judge_tallies(parts):
    """Limits on totals over all parts of a section -> (number of checks, list of problems)."""
    groups, problems = {}, []
    for p in parts:
        for t in p.tallies:
            groups.setdefault((p.key, t["what"]), []).append((p, t))
    for (key, what), g in groups.items():
        t0 = g[0][1]
        if len(g) != g[0][0].shards:
            problems.append((key, f"{what}: only {len(g)} of {g[0][0].shards} parts reported"))
        elif t0["kind"] == "sum":
            total = sum(t["value"] for _, t in g)
            if not total <= t0["limit"]:
                problems.append((key, f"{what}: {total:g} in total, limit {t0['limit']:g}"))
        else:
            seen = [t for _, t in g if t["any"]]
            spread = max(t["hi"] for t in seen) - min(t["lo"] for t in seen) if seen else 0
            if not spread <= t0["limit"]:
                problems.append((key, f"{what}: spread {spread:.3g}, limit {t0['limit']:g}"))
    return len(groups), problems


def format_parts(out, binaries_wanted, repo):
    """Host-side checks of the finished plugin files."""
    parts, notes = [], []
    exe = ".exe" if WINDOWS else ""
    validator = next((v for v in (repo / "tools/bin" / f"validator{exe}", out / "tools" / f"validator{exe}") if v.exists()), None)
    vst2check, vst3check = out / "tools" / f"vst2check{exe}", out / "tools" / f"vst3check{exe}"
    gui = [] if WINDOWS or os.environ.get("DISPLAY") else ["--no-gui"]
    if gui:
        notes.append("no X display: the plugin windows were not tested (try: xvfb-run python3 scripts/test.py --formats)")
    if not validator:
        notes.append(f"tools/bin/validator{exe} not found: VST3 validation skipped")
    if not vst2check.exists():
        notes.append(f"{vst2check} not found: VST2 host check skipped")
    if not vst3check.exists():
        notes.append(f"{vst3check} not found: VST3 host check skipped")
    low = {w.lower() for w in binaries_wanted}
    for d in sorted(out.iterdir()):
        if not d.is_dir() or (low and d.name.lower() not in low):
            continue

        class Holder:       # just enough of a Binary for run_part()
            name, plugin, path, sectioned = "format." + d.name, d.name, d / "x", False
        v3, v2 = d / "vst3" / f"{d.name}.vst3", d / "vst2" / (d.name + (".dll" if WINDOWS else ".so"))
        if validator and v3.exists():
            parts.append(Part(Holder, "validator", cmd=[str(validator), str(v3)]))
        if vst3check.exists() and v3.exists():
            parts.append(Part(Holder, "vst3", cmd=[str(vst3check), str(v3), "-s", VST3_SECTIONS] + gui))
            parts.append(Part(Holder, "vst3cpu", exclusive=True, cmd=[str(vst3check), str(v3), "-s", "cpu"]))
        if vst2check.exists() and v2.exists():
            parts.append(Part(Holder, "vst2", cmd=[str(vst2check), str(v2)] + gui))
        guicheck = d / "tests" / f"{d.name}_guicheck{exe}"
        if guicheck.exists() and not gui:       # the editor in a real window, with real mouse input

            class Window(Holder):
                name, path = "window." + d.name, d / "tests/window/x"       # (a folder of its own: it saves GUI settings)
            Window.path.parent.mkdir(exist_ok=True)
            parts.append(Part(Window, "window", cmd=[str(guicheck), "window"], pointer=not WINDOWS))
    return parts, notes


def main():
    repo = Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("plugins", nargs="*", help="plugin names (default: all)")
    ap.add_argument("--build-dir", type=Path, default=repo / "build")
    ap.add_argument("--only", default="", help="comma separated section names")
    ap.add_argument("--jobs", "-j", type=int, default=max(1, (os.cpu_count() or 4) - 2))
    ap.add_argument("--no-cpu", action="store_true", help="leave the CPU benchmarks out (busy machine)")
    ap.add_argument("--formats", action="store_true", help="also check the built VST3 / VST2 files (opens plugin windows briefly)")
    ap.add_argument("--timeout", type=float, default=900, help="seconds before a part counts as hung")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--verbose", "-v", action="store_true", help="print every part as it ends")
    a = ap.parse_args()

    out = a.build_dir.resolve() / "out"
    if not out.is_dir():
        sys.exit(f"test.py: {out} not found. Build first (cmake --build build), or pass --build-dir.")
    t0 = time.monotonic()
    binaries, missing = find_binaries(out, a.plugins)
    if not binaries and not missing:
        sys.exit(f"test.py: no test programs in {out}. Configure with -DZVELTA_BUILD_TESTS=ON.")
    only = {s for s in a.only.split(",") if s}
    problems = [("build", f"{p.name} was not built ({p})") for p in missing]
    with ThreadPoolExecutor(a.jobs) as pool:
        for b, err in zip(binaries, pool.map(list_sections, binaries)):
            if err:
                problems.append((b.name, err))
    if a.list:
        for b in binaries:
            print(b.name + ("" if b.sectioned else "   (no sections: runs in one piece)"))
            for s in b.sections:
                print(f"    {s['name']:<24}" + (f"{s['items']:>4} items" if s["items"] > 1 else "") + ("   exclusive" if s["exclusive"] else ""))
        for who, what in problems:
            print(f"{who}: {what}")
        return 1 if problems else 0

    times_file = a.build_dir.resolve() / "test-times.json"
    try:
        times = json.loads(times_file.read_text())
    except (OSError, ValueError):
        times = {}
    known = {s["name"] for b in binaries for s in b.sections}
    for s in sorted(only - known):
        problems.append(("--only", f"no test has a section '{s}'"))
    parts = [p for b in binaries for p in make_parts(b, only, a.jobs, times)]
    notes = []
    if a.formats:
        fp, notes = format_parts(out, a.plugins, repo)
        parts += fp
    if a.no_cpu:
        parts = [p for p in parts if not p.exclusive]
    for p in parts:
        if p.section == LEGACY:
            p.expected = times.get(p.key, 200.0)
    logs = a.build_dir.resolve() / "test-logs"
    for folder, section in {(logs / p.binary.name, p.section.strip("()")) for p in parts}:      # no leftovers of an earlier run
        for old in [folder / f"{section}.log", *folder.glob(f"{section}.*of*.log")]:
            old.unlink(missing_ok=True)
    normal = sorted((p for p in parts if not p.exclusive and not p.pointer), key=lambda p: -p.expected)
    pointer = [p for p in parts if p.pointer]
    alone = [p for p in parts if p.exclusive]
    print(f"{len(binaries)} test programs, {len(parts)} parts, {a.jobs} at a time" + (f", then {len(alone)} CPU benchmarks one by one" if alone else ""), flush=True)

    lock, count, tty = threading.Lock(), [0], sys.stdout.isatty()

    def report(p):
        with lock:
            count[0] += 1
            if a.verbose or p.problems:
                print(("\r" + " " * 78 + "\r" if tty else "") + f"  {'FAIL' if p.problems else 'ok  '} {p.seconds:6.1f} s  {p.title}", flush=True)
            if tty:
                print(f"\r  {count[0]}/{len(parts)} parts, {time.monotonic() - t0:.0f} s ", end="", flush=True)

    def work(p):
        run_part(p, logs, a.timeout)
        report(p)

    with ThreadPoolExecutor(a.jobs) as pool:
        for f in as_completed([pool.submit(work, p) for p in normal]):
            f.result()
    # old tests measure CPU inside the crowd: give a failed one a second chance alone, and say so
    for p in [p for p in normal if p.section == LEGACY and p.problems and not p.cmd]:
        first = p.problems
        run_part(p, logs, a.timeout)
        if not p.problems:
            p.notes.append("passed only when run alone; in parallel: " + first[0])
        report(p)
    for p in pointer + alone:
        work(p)
    if tty:
        print("\r" + " " * 78, end="\r")

    tally_checks, tally_problems = judge_tallies(parts)
    problems += tally_problems

    # ---- timings for the next run, table
    total = {}
    for p in parts:
        total[p.key] = total.get(p.key, 0.0) + p.seconds
    for k, v in total.items():
        times[k] = round(v, 2)
    try:
        times_file.write_text(json.dumps(times, indent=0, sort_keys=True))
    except OSError:
        pass
    ran_checks = {}
    for p in parts:
        ran_checks[p.key] = ran_checks.get(p.key, 0) + p.checks
    for t in {(p.key, t["what"]) for p in parts for t in p.tallies}:
        ran_checks[t[0]] += 1
    for p in parts:
        if p.binary.sectioned and p.shard == 1 and not ran_checks[p.key] and not p.problems:
            problems.append((p.key, "ran no checks at all"))

    print(f"\n{'test':<20}{'sections':>9}{'parts':>7}{'checks':>9}{'cpu s':>8}{'longest':>9}  result")
    rows = {}
    for p in parts:
        rows.setdefault(p.binary.name, []).append(p)
    bad_keys = {k for k, _ in problems}
    failed = bool(problems)
    for name, ps in rows.items():
        nfail = sum(bool(p.problems) for p in ps) + sum(p.key in bad_keys for p in ps if p.shard == 1) + (name in bad_keys)
        failed = failed or nfail > 0
        longest = max(ps, key=lambda p: p.seconds)
        legacy = any(p.section == LEGACY for p in ps)
        checks = sum(p.checks for p in ps) + len({(p.key, t["what"]) for p in ps for t in p.tallies})
        print(f"{name:<20}{'-' if legacy else len({p.section for p in ps}):>9}{len(ps):>7}{checks or '-':>9}{sum(p.seconds for p in ps):>8.0f}{longest.seconds:>8.1f}s  "
              + ("FAIL" if nfail else "ok") + ("" if legacy or not a.verbose else f"   (longest: {longest.section})"))
    for p in parts:
        for n in p.notes:
            print(f"note: {p.title}: {n}")
    for n in notes:
        print(f"note: {n}")
    details = [(p.title, x) for p in parts for x in p.problems] + problems
    if details:
        print(f"\n{len(details)} problem{'s' if len(details) > 1 else ''} (logs: {logs}):")
        last, shown = None, 0
        for who, what in details:
            if who != last:
                print(f"  {who}")
                last, shown = who, 0
            shown += 1
            if shown <= 12:
                print(f"      {what}")
            elif shown == 13:
                print("      ... (more in the log)")
    checks = sum(p.checks for p in parts) + tally_checks
    print(f"\n{'FAILED' if failed or details else 'PASSED'}: {checks} checks in {time.monotonic() - t0:.0f} s"
          + ("" if all(p.binary.sectioned or p.cmd for p in parts) else "  (old-style tests: some count no checks)"))
    return 1 if failed or details else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit("\ninterrupted")
