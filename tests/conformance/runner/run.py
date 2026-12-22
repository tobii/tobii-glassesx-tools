#!/usr/bin/env python3
"""Run the conformance cases against a built program.

Usage: run.py <path to glasses-gaze-overlay> [case name ...]

The comparison is deliberately not of encoded bytes. Four encoders exist, one per
platform plus two on Linux, and they produce different bytes from the same input. What
must agree is where the marker is, how big it is, and when each frame is: this reads
those back out of the decoded result.

The expectations were computed from the specification when the case was built. Nothing
here consults the program to decide what the answer should be.
"""

import collections
import math
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
CASES = ROOT / "tests" / "conformance" / "cases"

# A marker's own pixels, against a flat gray scene. Loose, because a lossy encoder moves
# them: what is being checked is where the marker is, not its exact color.
RED_MIN = 130
OTHER_MAX = 110

# SPEC 8.2: within one tick of the output timescale, and not growing along the file.
TICK_US = round(1_000_000 / 90_000) + 1

# The scene every synthetic recording carries, and the marker drawn onto it. Both are
# what ffmpeg decodes them to rather than what was written: the generator lays down a
# flat mid-gray, and limited-range luma of 128 comes back as 130.
SCENE_GRAY = 130
MARKER_RGB = (253, 0, 0)

# What macOS itself writes to stderr on GitHub's virtual Mac runners, which have no
# video scaler hardware: its video framework reports the paravirtual driver it looked
# for. A real Mac prints nothing of the kind, and the program cannot prevent it, so it is
# not counted as the program writing to stderr.
VIRTUAL_MACHINE_NOISE = ("IOServiceMatchingfailed for: AppleM2ScalerParavirtDriver",)

# How far either side of a ring's edge is not judged. The edge falls between pixels and
# nothing in SPEC 7 says which side a straddling pixel belongs to, so a band around it
# is left out rather than pinned to one encoder's rounding.
EDGE_BAND_PX = 2.0

# What a decoded picture may differ by away from those edges.
#
# Set from measured encoders, which are not close to each other. On a frame of nothing
# but flat gray, ffmpeg's worst pixel is 15 levels out, and a baseline-only encoder
# measured alongside it reached 74; the means are 0.044 and 0.121. The encoders on
# Windows and macOS cannot be measured from here, so these sit well above the worse of
# the two rather than snugly above it.
#
# What that buys is a guard against gross corruption, and only that: a color plane
# indexed with the wrong stride, a channel pair swapped, opacity compounding over a
# subsampled plane. It is deliberately not sensitive enough to see a marker leaking
# faintly into a frame that should have none — an encoder's own noise on flat gray can
# be larger than such a leak, so no threshold here could tell them apart. The case for that
# defect compares two transcodes of one recording against each other instead.
BACKGROUND_MAX_DIFF = 150
BACKGROUND_MEAN_DIFF = 0.5
MARKER_MAX_DIFF = 60

# Where the marker is, which is the check that carries the meaning.
CENTER_TOLERANCE_PX = 3.0

# How big it is. Measured at the edges of the distribution rather than at its extremes.
#
# The furthest marker pixel from the middle is the worst possible estimate of a ring's
# outer edge, because it is decided by one pixel. A lossy encoder leaves a few stray red
# pixels a little outside the ring, and on Windows one such pixel on one frame reported a
# radius of 29.3 for a ring that was drawn perfectly and measured 17.3 at its middle.
#
# A percentile ignores that tail and is also nearer the truth: chroma is stored at half
# resolution so a hard colored edge spreads about two pixels either way, which moves the
# extremes about 2 pixels but the ninety-eighth percentile only about 0.9. So these are
# tighter than the extremes allowed, not looser.
EDGE_PERCENTILE = 98
OUTER_TOLERANCE_PX = 3.0
INNER_TOLERANCE_PX = 3.0

# The middle of the ring, which is the steadiest measure of all: the median distance sits
# 0.3 from where it belongs. Nothing checked this before, and a marker of the wrong size
# moves it, so it is the check that would notice one.
MIDDLE_TOLERANCE_PX = 2.0


def decoded_frames(video: Path):
    """Every frame of a video, as (width, height, rgb bytes)."""
    probe = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "v:0",
         "-show_entries", "stream=width,height", "-of", "csv=p=0", str(video)],
        capture_output=True, text=True, check=True,
    )
    width, height = (int(v) for v in probe.stdout.strip().split(",")[:2])

    raw = subprocess.run(
        ["ffmpeg", "-v", "error", "-i", str(video), "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
        capture_output=True, check=True,
    ).stdout

    size = width * height * 3
    for start in range(0, len(raw) - size + 1, size):
        yield width, height, raw[start:start + size]


def at_percentile(sorted_values: list[float], percentile: float) -> float:
    """A value from a sorted list, by position rather than by interpolation."""
    return sorted_values[min(len(sorted_values) - 1,
                             max(0, round((len(sorted_values) - 1) * percentile / 100)))]


def marker_in(width: int, height: int, rgb: bytes):
    """Where the marker is in one frame, and how big, or None if there is none."""
    points = []
    for y in range(height):
        row = y * width * 3
        for x in range(width):
            at = row + (x * 3)
            if rgb[at] >= RED_MIN and rgb[at + 1] <= OTHER_MAX and rgb[at + 2] <= OTHER_MAX:
                points.append((x, y))

    if len(points) < 8:
        return None

    cx = sum(p[0] for p in points) / len(points)
    cy = sum(p[1] for p in points) / len(points)
    away = sorted(math.hypot(p[0] - cx, p[1] - cy) for p in points)
    return {
        "cx": cx,
        "cy": cy,
        "outer": at_percentile(away, EDGE_PERCENTILE),
        "inner": at_percentile(away, 100 - EDGE_PERCENTILE),
        "middle": at_percentile(away, 50),
    }


def pixel_fidelity(width: int, height: int, rgb: bytes, wanted: list[str]) -> str | None:
    """Whether a decoded picture is the scene with that marker on it, and nothing else.

    The geometry check above answers where the marker is, which is what the
    specification requires. This answers a coarser question the geometry check cannot:
    whether the rest of the picture is still the scene. A marker in exactly the right
    place, composited through a plane indexed with the wrong stride or blended once per
    subsampled sample, satisfies the geometry check and wrecks the picture.

    Judged against the picture's own most common color rather than SCENE_GRAY, so that
    an encoder handing the scene back a couple of levels off does not read as
    corruption. SPEC 7.3 declines to pin absolute color, and what is being looked for
    here covers areas rather than shifting everything by a level or two, so nothing
    hides behind that.
    """
    background = collections.Counter(rgb[i:i + 3] for i in range(0, len(rgb), 3)).most_common(1)[0][0]

    if wanted[1] == "none":
        center = None
    else:
        center = (float(wanted[2]), float(wanted[3]))
        outer = float(wanted[5])
        inner = max(0.0, outer - float(wanted[7]))

    worst_background = 0
    total_background = 0
    counted_background = 0
    worst_marker = 0

    for y in range(height):
        for x in range(width):
            if center is not None:
                away = math.hypot(x - center[0], y - center[1])
                if abs(away - outer) <= EDGE_BAND_PX or (inner > 0 and abs(away - inner) <= EDGE_BAND_PX):
                    continue
                on_marker = inner <= away <= outer
            else:
                on_marker = False

            at = (y * width + x) * 3
            expected = MARKER_RGB if on_marker else background
            for channel in range(3):
                difference = abs(rgb[at + channel] - expected[channel])
                if on_marker:
                    worst_marker = max(worst_marker, difference)
                else:
                    worst_background = max(worst_background, difference)
                    total_background += difference
                    counted_background += 1

    mean_background = total_background / counted_background if counted_background else 0.0

    if worst_background > BACKGROUND_MAX_DIFF:
        return f"the scene is {worst_background} levels out at its worst, past {BACKGROUND_MAX_DIFF}"
    if mean_background > BACKGROUND_MEAN_DIFF:
        return f"the scene is {mean_background:.2f} levels out on average, past {BACKGROUND_MEAN_DIFF}"
    if worst_marker > MARKER_MAX_DIFF:
        return f"the marker is {worst_marker} levels out at its worst, past {MARKER_MAX_DIFF}"
    return None


def marker_shape(width: int, height: int, rgb: bytes) -> list[str]:
    """A picture of the marker's own pixels, for a failure to show rather than describe.

    A geometry failure says the ring is the wrong size and cannot say why. Two rings on
    one frame, one blurred ring, and an arc of a ring all measure as one wrong number.
    Drawn out, they look nothing like each other.
    """
    points = [(x, y)
              for y in range(height)
              for x in range(width)
              if rgb[((y * width + x) * 3)] >= RED_MIN
              and rgb[((y * width + x) * 3) + 1] <= OTHER_MAX
              and rgb[((y * width + x) * 3) + 2] <= OTHER_MAX]
    if not points:
        return ["no marker pixels at all"]

    xs = [p[0] for p in points]
    ys = [p[1] for p in points]
    cx = sum(xs) / len(points)
    cy = sum(ys) / len(points)
    away = sorted(math.hypot(x - cx, y - cy) for x, y in points)

    ladder = (0, 1, 2, 5, 50, 95, 98, 99, 100)
    lines = [f"{len(points)} marker pixels, x {min(xs)}-{max(xs)}, y {min(ys)}-{max(ys)}",
             "distance from the middle, by percentile:",
             "  " + "".join(f"{q:>7}" for q in ladder),
             "  " + "".join(f"{at_percentile(away, q):>7.1f}" for q in ladder)]

    # Two columns and four rows to a character, so 160 by 120 fits in 80 by 30.
    marked = set(points)
    for row in range(0, height, 4):
        line = ""
        for column in range(0, width, 2):
            hits = sum(1 for dy in range(4) for dx in range(2)
                       if (column + dx, row + dy) in marked)
            # A cell holds eight pixels. One of them has to look different from none of
            # them, or a scattering of stray pixels reads as empty ground -- which is
            # what happened the first time this drawing was used in anger.
            line += "." if hits == 0 else "o+*#"[min(hits - 1, 3)]
        lines.append(line)
    return [one for one in lines if one.strip(".") != ""]


def video_timestamps(video: Path):
    listed = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "v:0",
         "-show_entries", "packet=pts_time", "-of", "csv=p=0", str(video)],
        capture_output=True, text=True, check=True,
    ).stdout
    return [round(float(line.strip().rstrip(",")) * 1_000_000)
            for line in listed.splitlines() if line.strip()]


def audio_packets(video: Path):
    """The output's audio frames: position in microseconds, duration, and bytes."""
    listed = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "a:0",
         "-show_entries", "packet=pts_time,duration_time,pos,size", "-of", "csv=p=0", str(video)],
        capture_output=True, text=True, check=True,
    ).stdout
    data = video.read_bytes()
    packets = []
    for line in listed.splitlines():
        if not line.strip():
            continue
        pts_time, duration_time, size, pos = line.strip().rstrip(",").split(",")
        packets.append((round(float(pts_time) * 1_000_000), float(duration_time),
                        data[int(pos):int(pos) + int(size)]))
    return packets


def audio_sample_rate(video: Path) -> int:
    listed = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "a:0",
         "-show_entries", "stream=sample_rate", "-of", "csv=p=0", str(video)],
        capture_output=True, text=True, check=True,
    ).stdout
    return int(listed.strip().rstrip(","))


def check_audio(case: Path, output: Path) -> list[str]:
    """SPEC 8 and 8.1 for the copied audio track, when the case has one."""
    expected_file = case / "expected" / "audio.txt"
    if not expected_file.exists():
        return []

    expected_times = [int(v) for v in expected_file.read_text().split()]
    expected_bytes = (case / "expected" / "audio.bin").read_bytes()
    packets = audio_packets(output)

    if len(packets) != len(expected_times):
        return [f"{len(packets)} audio frames, expected {len(expected_times)}"]

    failures = []
    # One tick of the audio track's own clock, which is its sample rate.
    audio_tick_us = round(1_000_000 / audio_sample_rate(output)) + 1
    for index, ((actual, _, _), expected) in enumerate(zip(packets, expected_times)):
        if abs(actual - expected) > audio_tick_us:
            failures.append(f"audio frame {index} at {actual}us, expected {expected}us")
            break

    if b"".join(data for _, _, data in packets) != expected_bytes:
        failures.append("the audio bytes differ from the recording's: audio is to be copied untouched")

    for index, (_, duration, _) in enumerate(packets):
        if duration <= 0:
            failures.append(f"audio frame {index} lasts no time: the track's frame length was not set")
            break

    return failures


def check_case(program: Path, case: Path) -> tuple[list[str], list[str]]:
    """Run one case, returning what was wrong with it."""
    failures = []
    expected_markers = (case / "expected" / "markers.txt").read_text().split("\n")
    expected_markers = [line for line in expected_markers if line.strip()]
    expected_times = [int(v) for v in (case / "expected" / "video.txt").read_text().split()]

    # Every backend has to agree with the specification, so the corpus can be pointed at
    # one of them in turn rather than only whichever the program would pick for itself.
    forced = os.environ.get("GGO_CONFORMANCE_ENCODER")
    args = ["--encoder", forced] if forced else []
    if (case / "args").exists():
        args += [line for line in (case / "args").read_text().split("\n") if line.strip()]

    with tempfile.TemporaryDirectory() as work:
        output = Path(work) / "result.mp4"
        run = subprocess.run(
            [str(program), "--force", "--output", str(output), *args, str(case / "recording")],
            capture_output=True, text=True,
        )
        if run.returncode != 0 or not output.exists():
            reason = run.stderr.strip().splitlines()[-1] if run.stderr.strip() else "no output"
            return [f"the program failed: {reason}"], []
        # A run that succeeded has nothing to report but its summary, which goes to
        # stdout. Anything on stderr is noise the user would see, such as a library's
        # own notices, which can come once per frame.
        written = [line for line in run.stderr.splitlines()
                   if line.strip() and line.strip() not in VIRTUAL_MACHINE_NOISE]
        if written:
            failures.append(f"wrote to stderr: {written[0]}")

        failures += check_audio(case, output)

        actual_times = video_timestamps(output)
        if len(actual_times) != len(expected_times):
            failures.append(f"{len(actual_times)} frames, expected {len(expected_times)}")
        else:
            worst_early = max(abs(a - e) for a, e in list(zip(actual_times, expected_times))[:3])
            worst_late = max(abs(a - e) for a, e in list(zip(actual_times, expected_times))[-3:])
            for index, (actual, expected) in enumerate(zip(actual_times, expected_times)):
                if abs(actual - expected) > TICK_US:
                    failures.append(f"frame {index} at {actual}us, expected {expected}us")
                    break
            # SPEC 8.2 asks for an error that does not grow along the file.
            if worst_late > worst_early + TICK_US:
                failures.append(f"timing drifts: {worst_early}us early on, {worst_late}us by the end")

        # Measure every picture before judging any, so a failure can report the whole
        # sequence. A one-frame content shift and a wrong gaze look identical frame by
        # frame and quite different laid out side by side.
        measured = []
        pictures = []
        for width, height, rgb in decoded_frames(output):
            measured.append(marker_in(width, height, rgb))
            pictures.append((width, height, rgb))

        if len(measured) != len(expected_markers):
            failures.append(f"{len(measured)} pictures decoded, expected {len(expected_markers)}")

        for index, (found, expectation) in enumerate(zip(measured, expected_markers)):
            wanted = expectation.split()

            if wanted[1] == "none":
                if found is not None:
                    failures.append(f"frame {index}: a marker at ({found['cx']:.0f},{found['cy']:.0f}), "
                                    "expected none")
                continue

            if found is None:
                failures.append(f"frame {index}: no marker, expected one at {wanted[2]},{wanted[3]}")
                continue

            cx, cy = float(wanted[2]), float(wanted[3])
            radius, thickness = float(wanted[5]), float(wanted[7])

            if abs(found["cx"] - cx) > CENTER_TOLERANCE_PX or abs(found["cy"] - cy) > CENTER_TOLERANCE_PX:
                failures.append(f"frame {index}: marker at ({found['cx']:.1f},{found['cy']:.1f}), "
                                f"expected ({cx},{cy})")
            inner = max(0.0, radius - thickness)
            middle = (inner + radius) / 2.0

            if abs(found["outer"] - radius) > OUTER_TOLERANCE_PX:
                failures.append(f"frame {index}: outer edge {found['outer']:.1f}, expected {radius}")
            if abs(found["inner"] - inner) > INNER_TOLERANCE_PX:
                failures.append(f"frame {index}: inner edge {found['inner']:.1f}, expected {inner}")
            if abs(found["middle"] - middle) > MIDDLE_TOLERANCE_PX:
                failures.append(f"frame {index}: middle of the ring {found['middle']:.1f}, expected {middle}")

        # After the geometry, and only on the frames it agreed about: a picture whose
        # marker is in the wrong place has already been reported, and measuring how far
        # its pixels are out as well would say the same thing twice.
        if not failures:
            for index, ((width, height, rgb), expectation) in enumerate(zip(pictures, expected_markers)):
                wrong = pixel_fidelity(width, height, rgb, expectation.split())
                if wrong is not None:
                    failures.append(f"frame {index}: {wrong}")
                    break

        # One drawing, of the first frame whose shape came out wrong. Enough to tell what
        # the picture is; more would bury it.
        wrong_shape = next((int(f.split()[1].rstrip(":")) for f in failures
                            if f.startswith("frame ") and ("radius" in f or "thickness" in f)), None)
        if wrong_shape is not None and wrong_shape < len(pictures):
            failures.append(f"frame {wrong_shape} drawn out:")
            failures += marker_shape(*pictures[wrong_shape])

        table = []
        for index in range(max(len(measured), len(expected_markers))):
            if index >= len(measured):
                shown = "no picture"
            elif measured[index] is None:
                shown = "none"
            else:
                shown = f"{measured[index]['cx']:.1f},{measured[index]['cy']:.1f}"

            if index >= len(expected_markers):
                asked = "nothing"
            else:
                wanted = expected_markers[index].split()
                asked = "none" if wanted[1] == "none" else f"{wanted[2]},{wanted[3]}"
            table.append(f"{index}: {shown:>13s}   expected {asked}")

    return failures, table



def check_batch(program: Path) -> list[str]:
    """Several recordings at once, which is the default and has its own way of failing.

    Spawning a helper program leaks its pipes into every child spawned beside it unless
    they are marked to close, and the parent then waits for an end of file that another
    child is holding open. It deadlocks rather than failing, so this is bounded by a
    timeout: a batch that has not finished six small recordings in a minute is stuck.
    """
    forced = os.environ.get("GGO_CONFORMANCE_ENCODER")
    source = CASES / "validity-declared" / "recording"

    with tempfile.TemporaryDirectory() as work:
        recordings = []
        for index in range(6):
            target = Path(work) / f"rec-{index}"
            shutil.copytree(source, target)
            recordings.append(str(target))

        command = [str(program), "--force"]
        if forced:
            command += ["--encoder", forced]
        command += ["-j", "6", *recordings]

        try:
            run = subprocess.run(command, capture_output=True, text=True, timeout=60)
        except subprocess.TimeoutExpired:
            return ["six recordings at once did not finish in a minute: deadlocked"]

        if run.returncode != 0:
            return [f"batch failed: {run.stderr.strip().splitlines()[-1] if run.stderr.strip() else 'no output'}"]

        written = list(Path(work).glob("*.mp4"))
        if len(written) != len(recordings):
            return [f"batch wrote {len(written)} outputs, expected {len(recordings)}"]

    return []

def check_naming(program: Path) -> list[str]:
    """Naming several recordings the way the README says to, and where the outputs land.

    Two things this has been wrong about. A shell expanding `*/` hands over paths with a
    trailing separator, which left the output named "-gaze-overlay.mp4" inside the
    recording instead of beside it. And shells on Windows expand nothing, so the same
    command arrived whole and was read as one directory that could not exist.
    """
    forced = os.environ.get("GGO_CONFORMANCE_ENCODER")
    source = CASES / "validity-declared" / "recording"
    encoder = ["--encoder", forced] if forced else []

    # The two forms the one documented command turns into, depending on the shell.
    for label, naming in (("a wildcard the shell did not expand", lambda work, names: [f"{work}/rec-*/"]),
                          ("paths with a trailing separator", lambda work, names: [f"{n}/" for n in names])):
        with tempfile.TemporaryDirectory() as work:
            names = []
            for index in range(3):
                target = Path(work) / f"rec-{index}"
                shutil.copytree(source, target)
                names.append(str(target))

            run = subprocess.run([str(program), "--force", *encoder, *naming(work, names)],
                                 capture_output=True, text=True, timeout=60)
            if run.returncode != 0:
                reason = run.stderr.strip().splitlines()[-1] if run.stderr.strip() else "no output"
                return [f"{label}: {reason}"]

            beside = sorted(q.name for q in Path(work).glob("*.mp4"))
            if beside != ["rec-0-gaze-overlay.mp4", "rec-1-gaze-overlay.mp4", "rec-2-gaze-overlay.mp4"]:
                inside = [str(q.relative_to(work)) for q in Path(work).rglob("*-gaze-overlay*.mp4")
                          if q.parent != Path(work)]
                return [f"{label}: wrote {beside or 'nothing'} beside the recordings"
                        + (f", and {inside} inside them" if inside else "")]

    return []


def check_foreign_names(program: Path) -> list[str]:
    """Folder names outside ASCII, for the recording and for the folder holding it.

    Windows gives a program its arguments in a legacy code page unless told otherwise, so
    these failed there, or ended the program, while working everywhere else.
    """
    forced = os.environ.get("GGO_CONFORMANCE_ENCODER")
    source = CASES / "validity-declared" / "recording"
    encoder = ["--encoder", forced] if forced else []

    # One with a letter from Western Europe, one in Japanese: no single legacy Windows
    # code page holds both.
    for name in ("G\u00f6teborg", "\u8996\u7dda"):
        with tempfile.TemporaryDirectory() as work:
            recording = Path(work) / name / name
            shutil.copytree(source, recording)
            run = subprocess.run([str(program), "--force", *encoder, str(recording)],
                                 capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
            if run.returncode != 0:
                return [f"{name!a}: exit status {run.returncode}: {run.stderr.strip()!a}"]
            beside = sorted(q.name for q in recording.parent.iterdir())
            if beside != sorted([name, f"{name}-gaze-overlay.mp4"]):
                return [f"{name!a}: the folder holds {ascii(beside)}"]

    return []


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

    worst = 0

    if not wanted:
        for label, check in (("batch", check_batch), ("naming", check_naming),
                             ("foreign-names", check_foreign_names)):
            failures = check(program)
            if failures:
                worst = 1
                print(f"FAIL {label}")
                for one in failures:
                    print(f"       {one}")
            else:
                print(f"ok   {label}")

    for case in cases:
        failures, table = check_case(program, case)
        if failures:
            worst = 1
            print(f"FAIL {case.name}")
            # Generous, because a failure may include a drawing of the frame.
            for one in failures[:48]:
                print(f"       {one}")
            if table:
                print("       measured vs expected, every picture:")
                for line in table:
                    print(f"         {line}")
        else:
            print(f"ok   {case.name}")

    return worst


if __name__ == "__main__":
    sys.exit(main())
