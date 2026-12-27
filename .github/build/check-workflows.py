#!/usr/bin/env python3
"""Checks that no job on the self-hosted Mac makes GitHub print a path before the private names are masked.

    check-workflows.py [<workflow.yml>...]   default: every workflow of this repository
    check-workflows.py --self-test

The logs are public, and a path on that Mac contains the user's name. Masks (::add-mask::) work from the moment the job's first step has
printed them, but the runner prints that step's script, shell and environment (the workflow's and the job's "env:" included) before it
runs. So for every job that can run on a self-hosted runner:
  1. the first step is the mask step ("::add-mask::" in its script), and nothing skips it there;
  2. nothing printed before it has run contains a path: "env:" of the workflow, the job and that step, "defaults:", the matrix, the
     job's name, container and services, the run's name, and that step's script and shell.
A job counts as self-hosted unless its runs-on is known to be one of GitHub's runners. Needs PyYAML (on GitHub's Ubuntu images).
See "Self-hosted macOS runner" in CONTRIBUTING.md."""
import pathlib
import re
import sys

import yaml

HOSTED = re.compile(r"(ubuntu|windows|macos)-[a-z0-9.-]+")
MATRIX_ONLY = re.compile(r"\$\{\{\s*matrix\.[\w-]+\s*\}\}")
MASK_IF = re.compile(r"(\$\{\{\s*)?(matrix\.platform == 'macos' && )?runner\.environment == 'self-hosted'(\s*\}\})?")

# contexts and variables that hold a path (or everything), and literal home folders
def member(context, names):
    return rf"\b{context}\s*(\.\s*|\[\s*['\"])({names})\b"

PATHS = re.compile("|".join([
    member("github", "workspace|action_path|event_path|env|path|output|state|step_summary"),
    member("runner", "temp|tool_cache|workspace"),
    r"\btoJSON\s*\(\s*(github|runner|env|job)\s*\)",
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


def maybe_self_hosted(job):
    runs_on = job.get("runs-on")
    if runs_on is None:  # a reusable workflow ("uses:"): its own file is checked
        return False
    if isinstance(runs_on, str):
        if HOSTED.fullmatch(runs_on):
            return False
        if MATRIX_ONLY.fullmatch(runs_on.strip()):  # the matrix lists its runners: hosted if it can't produce anything else
            matrix = " ".join(t for _, t in texts(job.get("strategy"), ""))
            return "self-hosted" in matrix or "${{" in matrix
    return True


def check(text, name):
    workflow = yaml.safe_load(text)
    problems = []
    for job_name, job in workflow.get("jobs", {}).items():
        if not maybe_self_hosted(job):
            continue
        at = f"{name}: job {job_name}"
        first = (job.get("steps") or [{}])[0]
        if "::add-mask::" not in str(first.get("run", "")):
            problems.append(f"{at}: the first step has to mask the private names (copy \"Mask private names\" from macos-build.yml)")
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
    mask = "      - run: echo \"::add-mask::$(id -un)\"\n"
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
        (1, "path in the matrix", job(extra="    strategy:\n      matrix:\n        d: ['~/x']\n")),
        (1, "path in the job's name", job(extra="    name: in ${{ github.workspace }}\n")),
        (1, "path in the mask step's env", job(steps=mask + "        env:\n          A: ${{ runner.temp }}\n")),
        (2, "no mask step (and the path in what is then the first step)", job(steps="")),
        (1, "checkout before the mask step", job(steps="      - uses: actions/checkout@v4\n" + mask)),
        (0, "mask step for self-hosted runners", job(steps=mask + "        if: runner.environment == 'self-hosted'\n")),
        (1, "mask step with another condition", job(steps=mask + "        if: github.event_name == 'push'\n")),
        (1, "expression that may choose the Mac", job(runs_on="${{ vars.X && fromJSON('[\"self-hosted\"]') || 'macos-15' }}", extra=env + "${{ github.workspace }}\n")),
        (1, "unknown runner", job(runs_on="${{ inputs.runner }}", extra=env + "${{ github.workspace }}\n")),
        (1, "self-hosted in the matrix", job(runs_on="${{ matrix.r }}", extra="    strategy:\n      matrix:\n        r: [ubuntu-24.04, self-hosted]\n" + env + "${{ github.workspace }}\n")),
        (0, "GitHub's runner", job(runs_on="ubuntu-24.04", steps="", extra=env + "${{ github.workspace }}\n")),
        (0, "GitHub's runners in the matrix", job(runs_on="${{ matrix.r }}", steps="", extra="    strategy:\n      matrix:\n        r: [ubuntu-24.04, macos-15]\n" + env + "${{ github.workspace }}\n")),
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
