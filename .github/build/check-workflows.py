#!/usr/bin/env python3
"""Checks that no job on the self-hosted Mac makes GitHub print a path before the private names are masked.

    check-workflows.py [<workflow.yml>...]   default: every workflow of this repository
    check-workflows.py --self-test

The logs are public, and a path on that Mac contains the user's name. Masks (::add-mask::) work from the moment the job's first step has
printed them, but the runner prints that step's script, shell and environment (the workflow's and the job's "env:" included) before it
runs. So for every job that can run on a self-hosted runner:
  1. the first step is the mask step, with exactly the script below, and nothing skips it there;
  2. nothing printed before it has run contains a path: "env:" of the workflow, the job and that step, "defaults:", the matrix, the
     job's name, container and services, the run's name, and that step's script and shell.
A value counts as a path if it may be one: also a whole context (github.*) and a repository variable (vars.X), whose content isn't known
here. A job counts as self-hosted unless every label its runs-on can have is one of GitHub's images (ubuntu-24.04, not "macOS"). Needs PyYAML (on GitHub's Ubuntu images).
See "Self-hosted macOS runner" in CONTRIBUTING.md."""
import pathlib
import re
import sys

import yaml

# the mask step's script: the same list as privateNames() in mac-runner.sh
MASK_SCRIPT = """\
for v in "$(id -un)" "$(id -F 2>/dev/null || true)" "$(hostname -s 2>/dev/null || true)" "$(hostname 2>/dev/null || true)" \\
         "$(scutil --get ComputerName 2>/dev/null || true)" "$(scutil --get LocalHostName 2>/dev/null || true)"; do
  if [ "${#v}" -ge 3 ]; then echo "::add-mask::$v"; fi
done
"""
# GitHub's images: https://docs.github.com/actions/reference/runners/github-hosted-runners
HOSTED = re.compile(r"ubuntu-(latest|slim|\d\d\.\d\d)(-arm)?|windows-(latest|\d{4}(-vs\d{4})?|\d\d-arm)|macos-(latest|\d\d)(-(intel|large|xlarge))?")
MATRIX_KEY = re.compile(r"\$\{\{\s*matrix\.([\w-]+)\s*\}\}")
MASK_IF = re.compile(r"(\$\{\{\s*)?(matrix\.platform == 'macos' && )?runner\.environment == 'self-hosted'(\s*\}\})?")

# contexts and variables that hold a path (or everything), and literal home folders
def member(context, names):
    return rf"\b{context}\s*(\.\s*|\[\s*['\"])({names})\b"

def whole(context):
    return rf"\b{context}\s*(\.\s*\*|\[\s*\*)"

PATHS = re.compile("|".join([
    member("github", "workspace|action_path|event_path|env|path|output|state|step_summary"),
    member("runner", "temp|tool_cache|workspace"),
    whole("github"), whole("runner"), whole("env"), whole("job"), whole("vars"), member("vars", r"[\w-]+"),
    r"\btoJSON\s*\(\s*(github|runner|env|job|vars)\s*\)",
    r"\b(RUNNER_(TEMP|TOOL_CACHE|WORKSPACE)|GITHUB_(WORKSPACE|ENV|PATH|OUTPUT|STATE|STEP_SUMMARY|EVENT_PATH|ACTION_PATH))\b",
    r"\$\{?(HOME|TMPDIR|USER|LOGNAME)\b", r"/Users/", r"(^|[\s:=\"'])~/",
]), re.IGNORECASE)


def texts(value, where):
    """every string in a YAML value (keys too), with its place"""
    if isinstance(value, dict):
        for k, v in value.items():
            yield where, str(k)
            yield from texts(v, f"{where}.{k}")
    elif isinstance(value, list):
        for i, v in enumerate(value):
            yield from texts(v, f"{where}[{i}]")
    elif value is not None:
        yield where, str(value)


def matrix_values(job, key):
    """all values of a matrix key, None if they aren't known here (an expression) or there are none"""
    matrix = (job.get("strategy") or {}).get("matrix")
    if not isinstance(matrix, dict):
        return None
    values = matrix.get(key, [])
    include = matrix.get("include", [])
    if not isinstance(values, list) or not isinstance(include, list):
        return None
    return [*values, *(entry[key] for entry in include if key in entry)] or None


def maybe_self_hosted(job):
    runs_on = job.get("runs-on")
    if runs_on is None:  # a reusable workflow ("uses:"): its own file is checked
        return False
    labels = [runs_on]
    if isinstance(runs_on, str) and (key := MATRIX_KEY.fullmatch(runs_on.strip())):
        labels = matrix_values(job, key[1])
    elif isinstance(runs_on, list):
        labels = runs_on
    return not labels or not all(isinstance(label, str) and HOSTED.fullmatch(label) for label in labels)


def check(text, name):
    workflow = yaml.safe_load(text)
    problems = []
    for job_name, job in workflow.get("jobs", {}).items():
        if not maybe_self_hosted(job):
            continue
        at = f"{name}: job {job_name}"
        first = (job.get("steps") or [{}])[0]
        if str(first.get("run", "")).strip() != MASK_SCRIPT.strip():
            problems.append(f"{at}: the first step has to be the mask step, unchanged (copy \"Mask private names\" from macos-build.yml)")
        elif "if" in first and not MASK_IF.fullmatch(str(first["if"]).strip()):
            problems.append(f"{at}: the mask step's condition may skip it on the self-hosted Mac: {first['if']}")
        printed = [
            ("run-name", workflow.get("run-name")), ("env", workflow.get("env")), ("defaults", workflow.get("defaults")),
            *((f"job {job_name}: {key}", job.get(key)) for key in ("name", "env", "defaults", "strategy", "container", "services", "environment")),
            *((f"job {job_name}: first step: {key}", first.get(key)) for key in ("name", "env", "run", "shell", "with", "working-directory")),
        ]
        for where, value in printed:
            for place, content in texts(value, where):
                if PATHS.search(content):
                    problems.append(f"{name}: {place}: a path is printed before the private names are masked; "
                                    "set it in a step after the mask step, through $GITHUB_ENV")
    return problems


def self_test():
    def step(script):
        return "      - run: |\n" + "".join(f"          {line}\n" for line in script.splitlines())
    mask = step(MASK_SCRIPT)
    def matrix(r, value="${{ github.workspace }}"):  # a job whose runner comes from the matrix key r, with a path in its env
        return job(runs_on="${{ matrix.r }}", extra=f"    strategy:\n      matrix:\n        {r}\n" + env + value + "\n")
    def job(runs_on="[self-hosted, macOS]", extra="", steps=mask, top=""):
        return f"{top}jobs:\n  j:\n    runs-on: {runs_on}\n{extra}    steps:\n{steps}      - run: echo ${{{{ github.workspace }}}}\n"
    env = "    env:\n      A: "
    cases = [  # expected number of problems, description, workflow
        (0, "clean self-hosted job, path in a later step", job()),
        (0, "harmless env", job(extra=env + "clang-${{ matrix.arch }}\n")),
        (1, "github.workspace in the job's env", job(extra=env + "${{ github.workspace }}/x\n")),
        (1, "index syntax", job(extra=env + "${{ github['workspace'] }}/x\n")),
        (1, "whole context", job(extra=env + "${{ toJSON(github) }}\n")),
        (1, "runner.temp in the workflow's env", job(top="env:\n  A: ${{ runner.temp }}\n")),
        (1, "literal home folder", job(extra=env + "/Users/someone/x\n")),
        (1, "HOME", job(extra=env + "$HOME/x\n")),
        (1, "all of a context", job(extra=env + "${{ join(github.*, ',') }}\n")),
        (1, "all of the runner context", job(extra=env + "${{ join(runner.*, ',') }}\n")),
        (1, "repository variable", job(extra=env + "${{ vars.WORK_FOLDER }}\n")),
        (1, "path in the matrix", job(extra="    strategy:\n      matrix:\n        d: ['~/x']\n")),
        (1, "path in the job's name", job(extra="    name: in ${{ github.workspace }}\n")),
        (1, "path in the mask step's env", job(steps=mask + "        env:\n          A: ${{ runner.temp }}\n")),
        (2, "no mask step (and the path in what is then the first step)", job(steps="")),
        (1, "checkout before the mask step", job(steps="      - uses: actions/checkout@v4\n" + mask)),
        (1, "pwd before the masking", job(steps=step("pwd\n" + MASK_SCRIPT))),
        (1, "first step masks something else", job(steps=step('echo "::add-mask::abc"'))),
        (1, "a name missing in the mask step", job(steps=step(MASK_SCRIPT.replace('"$(id -un)" ', "")))),
        (0, "mask step for self-hosted runners", job(steps=mask + "        if: runner.environment == 'self-hosted'\n")),
        (1, "mask step with another condition", job(steps=mask + "        if: github.event_name == 'push'\n")),
        (1, "expression that may choose the Mac", job(runs_on="${{ vars.X && fromJSON('[\"self-hosted\"]') || 'macos-15' }}", extra=env + "${{ github.workspace }}\n")),
        (1, "unknown runner", job(runs_on="${{ inputs.runner }}", extra=env + "${{ github.workspace }}\n")),
        (0, "GitHub's runner", job(runs_on="ubuntu-24.04", steps="", extra=env + "${{ github.workspace }}\n")),
        (0, "GitHub's runner in a list", job(runs_on="[macos-15-intel]", steps="", extra=env + "${{ github.workspace }}\n")),
        (0, "GitHub's runners in the matrix", matrix("r: [ubuntu-24.04-arm, macos-15, windows-11-arm]")),
        (0, "GitHub's runners in the matrix's include", matrix("include: [{r: ubuntu-latest}, {r: macos-15}]")),
        (1, "self-hosted in the matrix", matrix("r: [ubuntu-24.04, self-hosted]")),
        (1, "bare macOS label in the matrix", matrix("r: [ubuntu-24.04, macOS]")),
        (1, "bare macOS label in the matrix's include", matrix("include: [{r: ubuntu-24.04}, {r: macOS}]")),
        (1, "matrix key without values", matrix("other: [ubuntu-24.04]")),
        (2, "matrix from an expression (the variable in it, and the env)", matrix("r: ${{ fromJSON(vars.RUNNERS) }}")),
        (1, "bare macOS label", job(runs_on="macOS", extra=env + "${{ github.workspace }}\n")),
        (1, "own label that looks like GitHub's", job(runs_on="macos-mini", extra=env + "${{ github.workspace }}\n")),
    ]
    failed = 0
    for expected, what, text in cases:
        found = check(text, "test")
        ok = len(found) == expected
        failed += not ok
        print(f"{'ok' if ok else 'FAILED'}: {what}" + ("" if ok else f" (expected {expected}): {found}"))
    print(f"== check-workflows.py self-test: {f'{failed} failed' if failed else 'all passed'}")
    return failed


def main(args):
    if args == ["--self-test"]:
        return 1 if self_test() else 0
    folder = pathlib.Path(__file__).resolve().parent.parent / "workflows"
    files = [pathlib.Path(a) for a in args] or sorted([*folder.glob("*.yml"), *folder.glob("*.yaml")])
    if not files:
        print("no workflows found", file=sys.stderr)
        return 2
    problems = [p for f in files for p in check(f.read_text(encoding="utf-8"), f.name)]
    for p in problems:
        print(f"::error::{p}")
    print(f"== {len(files)} workflows checked, {len(problems)} problems")
    return 1 if problems else 0


sys.exit(main(sys.argv[1:]))
