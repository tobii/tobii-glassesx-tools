#!/usr/bin/env python3
"""Run the converter's conformance cases against a built program.

Usage: run.py <path to glasses-data-convert> [case name ...]

Each case is run on a copy of its recording, and what the program did is compared with
what the case says docs/SPEC-glasses-data-convert.md requires: the exit status, the
messages on standard error, and every file in the output folder.

JSON Lines files are compared record by record as JSON, keeping each number's text and
each object's key order, so that how a string's characters are escaped is not pinned but
everything the specification does say is. Every other file is compared byte for byte.

The expectations were computed from the specification when the case was built. Nothing
here consults the program to decide what the answer should be.
"""

import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
CASES = ROOT / "tests" / "convert-conformance" / "cases"

# Folder names no single legacy Windows code page can hold together: one with a letter
# from Western Europe, one in Japanese.
FOREIGN_NAMES = ["G\u00f6teborg", "\u8996\u7dda"]

SUMMARY = re.compile(r"^\d+ of \d+ recordings? converted$")


def json_lines(data: bytes, label: str) -> tuple[list, list[str]]:
    """The records of a JSON Lines file, numbers kept as written, or what is wrong with it."""
    problems = []
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        return [], [f"{label}: not UTF-8"]
    if "\r" in text:
        problems.append(f"{label}: holds a carriage return; lines end with a line feed alone")
    if text and not text.endswith("\n"):
        problems.append(f"{label}: the last line does not end with a line feed")
    records = []
    for number, line in enumerate(text.split("\n")[:-1] if text else [], start=1):
        try:
            records.append(json.loads(line, parse_float=str, parse_int=str, object_pairs_hook=list))
        except json.JSONDecodeError as error:
            problems.append(f"{label}: line {number} is not one JSON object: {error}")
    return records, problems


def first_difference(actual: bytes, expected: bytes, label: str) -> str:
    a = actual.decode("utf-8", "replace").split("\n")
    e = expected.decode("utf-8", "replace").split("\n")
    for number, (one, other) in enumerate(zip(a, e), start=1):
        if one != other:
            return f"{label}: line {number} is\n         {one!r}\n       expected\n         {other!r}"
    return f"{label}: {len(a) - 1} lines, expected {len(e) - 1}"


def compare_folder(actual: Path, expected: Path) -> list[str]:
    failures = []
    have = sorted(p.name for p in actual.iterdir())
    want = sorted(p.name for p in expected.iterdir())
    if have != want:
        return [f"the output folder holds {have}, expected {want}"]

    for name in want:
        got, wanted = (actual / name).read_bytes(), (expected / name).read_bytes()
        if name.endswith(".jsonl"):
            got_records, problems = json_lines(got, name)
            wanted_records, _ = json_lines(wanted, name)
            failures += problems
            if got_records != wanted_records:
                failures.append(first_difference(got, wanted, name))
        elif got != wanted:
            failures.append(first_difference(got, wanted, name))
    return failures


def check_messages(stderr: str, recording: str, expected: Path) -> list[str]:
    """Each expected message is fragments, tab-separated, that one line must hold."""
    wanted = []
    if expected.exists():
        wanted = [line.split("\t") for line in expected.read_text().split("\n") if line.strip()]
    lines = [line for line in stderr.split("\n") if line.strip() and not SUMMARY.match(line.strip())]

    if len(lines) != len(wanted):
        shown = "\n         ".join(lines) or "nothing"
        return [f"{len(lines)} messages on standard error, expected {len(wanted)}:\n         {shown}"]

    failures = []
    for line, fragments in zip(lines, wanted):
        # SPEC 6: each message names the recording.
        if not line.startswith(recording + ": "):
            failures.append(f"a message does not start by naming the recording: {line}")
        missing = [f for f in fragments if f.lower() not in line.lower()]
        if missing:
            failures.append(f"a message lacks {missing}: {line}")
    return failures


def check_case(program: Path, case: Path) -> list[str]:
    args = []
    if (case / "args").exists():
        args = [line for line in (case / "args").read_text().split("\n") if line.strip()]
    status = int((case / "expected" / "status").read_text())

    with tempfile.TemporaryDirectory() as work:
        recording = Path(work) / "recording"
        shutil.copytree(case / "recording", recording)
        out = Path(work) / "out"
        out.mkdir()
        if (case / "existing").exists():
            shutil.copytree(case / "existing", out / "recording-data")

        run = subprocess.run([str(program), *args, "--output", str(out), str(recording)],
                             capture_output=True, text=True, encoding="utf-8")

        failures = []
        if run.returncode != status:
            reason = run.stderr.strip().splitlines()[-1] if run.stderr.strip() else "nothing on standard error"
            failures.append(f"exit status {run.returncode}, expected {status} ({reason})")
        failures += check_messages(run.stderr, str(recording), case / "expected" / "messages")

        # SPEC 5: the folder is written atomically, so nothing else is ever left in the
        # destination, whether the recording succeeded or failed.
        leftover = sorted(p.name for p in out.iterdir() if p.name != "recording-data")
        if leftover:
            failures.append(f"left behind in the destination: {leftover}")

        written = out / "recording-data"
        if (case / "expected" / "output").exists():
            if written.is_dir():
                failures += compare_folder(written, case / "expected" / "output")
            else:
                failures.append("no output folder")
        elif (case / "existing").exists():
            if not written.is_dir():
                failures.append("the existing output folder was removed")
            else:
                failures += [f"the existing folder changed: {f}"
                             for f in compare_folder(written, case / "existing")]
        elif written.exists():
            failures.append("an output folder was written, expected none")

        # The recording is read, never written.
        failures += [f"the recording changed: {f}" for f in compare_folder(recording, case / "recording")]
        return failures


def check_batch(program: Path) -> list[str]:
    """SPEC 6 with SPEC 5's default destination: several recordings in one run, named the
    way a shell hands them over, one of them failing.

    A wildcard is given unexpanded, since shells on Windows do not expand it, and a path
    with a trailing separator, which is how a shell expands `*/`. Each output goes beside
    its recording, named after it, and the failing one stops neither the others nor the
    exit status from saying so.
    """
    good = CASES / "recording-jsonl"
    bad = CASES / "no-data-files"

    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        for index in range(3):
            shutil.copytree(good / "recording", root / f"rec-{index}")
        shutil.copytree(bad / "recording", root / "broken")

        run = subprocess.run([str(program), str(root / "rec-*"), str(root / "broken") + "/"],
                             capture_output=True, text=True, encoding="utf-8", timeout=120)
        failures = []
        if run.returncode != 1:
            failures.append(f"exit status {run.returncode}, expected 1: one recording of four failed")

        named = [line for line in run.stderr.split("\n") if str(root / "broken") in line]
        if not named:
            failures.append(f"no message names the failed recording:\n         {run.stderr.strip()}")

        beside = sorted(p.name for p in root.iterdir())
        wanted = ["broken", "rec-0", "rec-0-data", "rec-1", "rec-1-data", "rec-2", "rec-2-data"]
        if beside != wanted:
            failures.append(f"the folder holds {beside}, expected {wanted}")
        for index in range(3):
            output = root / f"rec-{index}-data"
            if output.is_dir():
                failures += compare_folder(output, good / "expected" / "output")
        return failures


def check_foreign_names(program: Path) -> list[str]:
    """Folder names outside ASCII, as the recording, the parent of one, and the destination.

    Windows gives a program its arguments in a legacy code page unless told otherwise, so
    these failed there, or ended the program, while working everywhere else.
    """
    good = CASES / "recording-jsonl"
    bad = CASES / "no-data-files"
    failures = []

    for name in FOREIGN_NAMES:
        with tempfile.TemporaryDirectory() as work:
            parent = Path(work) / name
            shutil.copytree(good / "recording", parent / name)
            shutil.copytree(bad / "recording", parent / f"{name}-broken")
            out = parent / "out"
            out.mkdir()

            # Beside the recording, found through a wildcard, and into a named folder.
            for args, output in (([str(parent / name)], parent / f"{name}-data"),
                                 ([str(parent / f"{name[0]}*{name[-1]}")], parent / f"{name}-data"),
                                 (["--output", str(out), str(parent / name)], out / f"{name}-data")):
                run = subprocess.run([str(program), *args], capture_output=True, text=True,
                                     encoding="utf-8", errors="replace", timeout=120)
                if run.returncode != 0:
                    failures.append(f"{name!a}: exit status {run.returncode}: {run.stderr.strip()!a}")
                elif not output.is_dir():
                    failures.append(f"{name!a}: no output folder; the parent holds "
                                    f"{ascii(sorted(p.name for p in parent.iterdir()))}")
                else:
                    failures += compare_folder(output, good / "expected" / "output")
                    shutil.rmtree(output)

            # A message has to name the recording legibly too.
            broken = str(parent / f"{name}-broken")
            run = subprocess.run([str(program), broken], capture_output=True, text=True,
                                 encoding="utf-8", errors="replace", timeout=120)
            if run.returncode != 1 or broken not in run.stderr:
                failures.append(f"{name!a}: a failing recording gave exit status {run.returncode}, "
                                f"expected 1 and its name: {run.stderr.strip()!a}")
    return failures


def check_not_a_directory(program: Path) -> list[str]:
    """SPEC 7: a recording that is not there fails, and says which."""
    with tempfile.TemporaryDirectory() as work:
        missing = Path(work) / "absent"
        run = subprocess.run([str(program), str(missing)], capture_output=True, text=True, encoding="utf-8")
        failures = []
        if run.returncode != 1:
            failures.append(f"exit status {run.returncode}, expected 1")
        if "absent" not in run.stderr:
            failures.append(f"no message names it: {run.stderr.strip()}")
        if any(Path(work).iterdir()):
            failures.append(f"wrote {sorted(p.name for p in Path(work).iterdir())}")
        return failures


def main() -> int:
    if len(sys.argv) < 2:
        sys.exit(__doc__)

    program = Path(sys.argv[1]).resolve()
    wanted = sys.argv[2:]

    cases = sorted(d for d in CASES.iterdir() if d.is_dir())
    if wanted:
        cases = [c for c in cases if c.name in wanted]
    if not cases:
        sys.exit("no cases found")

    checks = [(case.name, lambda case=case: check_case(program, case)) for case in cases]
    if not wanted:
        checks += [("batch", lambda: check_batch(program)),
                   ("foreign-names", lambda: check_foreign_names(program)),
                   ("not-a-directory", lambda: check_not_a_directory(program))]

    worst = 0
    for label, check in checks:
        failures = check()
        if failures:
            worst = 1
            print(f"FAIL {label}")
            for one in failures[:20]:
                print(f"       {one}")
        else:
            print(f"ok   {label}")
    return worst


if __name__ == "__main__":
    sys.exit(main())
