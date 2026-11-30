"""Headless regression baseline: run fixed scenarios and compare state + frame checksum.

usage:
  python tools/regress.py            # compare against tests/baseline.txt (exit 1 on any difference)
  python tools/regress.py --update   # (re)record the baseline
  python tools/regress.py --shots    # also save PNG screenshots to build/shots/regress/

Each scenario is a list of faceoff.exe arguments; the run is deterministic, so the final
state and checksum must match exactly. When a change is intended, look at the --shots
images, then --update and commit the new baseline together with the change.
"""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
EXE = os.path.join(ROOT, "build", "debug", "faceoff.exe")
BASELINE = os.path.join(ROOT, "tests", "baseline.txt")

# keys to reach a match: skip intro, Exhibition, Vancouver vs Edmonton, then the pre-game menus
TO_MATCH = ["--press", "5:space", "--press", "10:enter", "--press", "15:enter", "--press", "20:down", "--press", "25:enter",
            "--press", "40:enter", "--press", "55:enter"]  # Game Options: Looks OK; coach menu: Play Hockey

SCENARIOS = {
    "intro-present":   ["--frames", "100"],
    "intro-logo":      ["--frames", "300"],
    "intro-credits":   ["--frames", "900"],
    "intro-43":        ["--frames", "300", "--narrow"],
    "intro-219":       ["--frames", "300", "--size", "3440x1440"],
    "intro-144fps":    ["--frames", "720", "--fps", "144"],
    "menu":            ["--frames", "60", "--press", "10:space"],
    "menu-down":       ["--frames", "80", "--press", "10:space", "--press", "40:down"],
    "quit-prompt":     ["--frames", "90", "--press", "10:space", "--press", "40:esc"],
    "teamsel":         ["--frames", "70", "--press", "10:space", "--press", "20:enter", "--press", "30:down", "--press", "40:enter"],
    "attract-demo":    ["--frames", "2300"],
    "league-menu":     ["--frames", "120", "--press", "5:space", "--press", "10:down", "--press", "15:enter"],
    "game-options":    ["--frames", "35", "--press", "5:space", "--press", "10:enter", "--press", "15:enter", "--press", "20:down", "--press", "25:enter"],
    "match-faceoff":   ["--frames", "200"] + TO_MATCH,
    "match-600":       ["--frames", "600"] + TO_MATCH,
    "match-1800":      ["--frames", "1800"] + TO_MATCH,
    "match-43":        ["--frames", "600", "--narrow"] + TO_MATCH,
    "match-skate":     ["--frames", "1000", "--hold", "700:1000:right"] + TO_MATCH,
    "match-219":       ["--frames", "1200", "--size", "3440x1440"] + TO_MATCH,
    "match-144fps":    ["--frames", "1440", "--fps", "144"] + TO_MATCH,
}

LINE = re.compile(r"headless: .* state (\S+), framebuffer (\d+)x200, checksum ([0-9a-f]{8})")


def run(name, args, shots):
    cmd = [EXE, "--headless"] + args
    if shots:
        os.makedirs(os.path.join(ROOT, "build", "shots", "regress"), exist_ok=True)
        cmd += ["--screenshot", os.path.join(ROOT, "build", "shots", "regress", name + ".bmp")]
    env = dict(os.environ)
    env["PATH"] = r"C:\msys64\ucrt64\bin;" + env.get("PATH", "")
    out = subprocess.run(cmd, cwd=ROOT, env=env, capture_output=True, text=True, timeout=600)
    m = None
    for line in (out.stdout + out.stderr).splitlines():
        m = LINE.search(line) or m
    if not m:
        return "ERROR", (out.stdout + out.stderr)[-300:]
    if shots:
        subprocess.run([sys.executable, os.path.join(HERE, "bmp2png.py"),
                        os.path.join(ROOT, "build", "shots", "regress", name + ".bmp"), "--scale", "2"],
                       capture_output=True)
    return f"{m.group(1)} {m.group(2)} {m.group(3)}", ""


def main():
    update = "--update" in sys.argv
    shots = "--shots" in sys.argv
    base = {}
    if os.path.exists(BASELINE):
        for line in open(BASELINE, encoding="utf-8"):
            if line.strip() and not line.startswith("#"):
                k, v = line.rstrip("\n").split("  ", 1)
                base[k] = v
    results, fails = {}, 0
    for name, args in SCENARIOS.items():
        got, err = run(name, args, shots)
        results[name] = got
        want = base.get(name)
        if update:
            status = "recorded"
        elif want is None:
            status = "NEW (no baseline)"
            fails += 1
        elif want == got:
            status = "ok"
        else:
            status = f"DIFF (baseline {want})"
            fails += 1
        print(f"{name:16} {got:32} {status}" + (f"\n    {err}" if err else ""))
    if update:
        os.makedirs(os.path.dirname(BASELINE), exist_ok=True)
        with open(BASELINE, "w", encoding="utf-8", newline="\n") as f:
            f.write("# tools/regress.py baseline: scenario  state width checksum\n")
            for k, v in results.items():
                f.write(f"{k}  {v}\n")
        print(f"baseline written: {BASELINE}")
        return 0
    print(f"{len(SCENARIOS) - fails}/{len(SCENARIOS)} match the baseline")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
