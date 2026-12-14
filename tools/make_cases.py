#!/usr/bin/env python3
"""Build the conformance cases under tests/conformance/cases.

A case is a recording plus the output the specification requires from it. The recording
is generated here; the expected values are *computed from the specification*, by the
rules written out again in this file, and never taken from running the tool. A corpus
whose expectations came from the program under test only says the program agrees with
itself.

Run from anywhere:  tools/make_cases.py
"""

import gzip
import math
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CASES = ROOT / "tests" / "conformance" / "cases"

# --- the wire format ------------------------------------------------------------------

def varint(value: int) -> bytes:
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)

def tag(field: int, wire: int) -> bytes:
    return varint((field << 3) | wire)

def varint_field(field: int, value: int) -> bytes:
    return tag(field, 0) + varint(value)

def float_field(field: int, value: float) -> bytes:
    return tag(field, 5) + struct.pack("<f", value)

def bytes_field(field: int, payload: bytes) -> bytes:
    return tag(field, 2) + varint(len(payload)) + payload

def delimited(records: list[bytes]) -> bytes:
    return b"".join(varint(len(r)) + r for r in records)

def gzipped(data: bytes) -> bytes:
    # mtime fixed so a regenerated case is byte-identical when nothing changed.
    return gzip.compress(data, mtime=0)

# --- the schema, in both generations --------------------------------------------------

SCHEMA_WITH_VALIDITY = """syntax = "proto3";
package com.tobii.glasses.data;

message Point2D { float x = 1; float y = 2; }
message Gaze2D { int64 timestamp_us = 1; Point2D gaze = 2; bool valid = 3; }

message GlassesEvent {
  int64 timestamp_us = 1;
  oneof event {
    EventConnected connected = 2;
    EventDisconnected disconnected = 3;
    EventCollectingStarted collecting_started = 4;
    EventCollectingStopped collecting_stopped = 5;
    EventFrameDropped frame_dropped = 8;
  }
}
message EventConnected {}
message EventDisconnected {}
message EventCollectingStarted {}
message EventCollectingStopped {}
message EventFrameDropped {
  int32 last_frame_number = 1;
  int64 last_frame_timestamp_us = 2;
  int64 current_frame_timestamp_us = 3;
  string info = 4;
}
"""

# The earlier generation, which has no notion of invalid gaze at all.
SCHEMA_WITHOUT_VALIDITY = SCHEMA_WITH_VALIDITY.replace(
    "message Gaze2D { int64 timestamp_us = 1; Point2D gaze = 2; bool valid = 3; }",
    "message Gaze2D { int64 timestamp_us = 1; Point2D gaze = 2; }",
)

def gaze_record(timestamp_us: int, x: float, y: float, valid: bool | None) -> bytes:
    record = varint_field(1, timestamp_us)
    record += bytes_field(2, float_field(1, x) + float_field(2, y))
    # A false boolean is never encoded: protobuf omits a field holding its default. So
    # "invalid" is the absence of the field, which is why the schema decides what
    # absence means.
    if valid:
        record += varint_field(3, 1)
    return record

def event_record(timestamp_us: int, variant_field: int | None) -> bytes:
    record = varint_field(1, timestamp_us)
    if variant_field is not None:
        record += bytes_field(variant_field, b"")
    return record

# --- the video ------------------------------------------------------------------------

AUDIO_RATE = 48_000

def scene_video(path: Path, width: int, height: int, frames: int, fps: int, *,
                audio: bool = False, bframes: bool = False) -> None:
    """A recording's scene video: flat mid-gray, so anything the marker changes stands out.

    `audio` adds an AAC track, as the glasses record one. `bframes` stores the video with
    frames predicted from later ones, so that samples are kept in a different order from
    the one they are shown in; the glasses do not record that way, but nothing in the
    specification rules it out.
    """
    frame = bytes([128]) * (width * height) + bytes([128]) * (width * height // 2)
    command = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
               "-f", "rawvideo", "-pix_fmt", "yuv420p", "-s", f"{width}x{height}", "-r", str(fps),
               "-i", "-"]
    if audio:
        # A tone rather than silence, so the bytes of one frame differ from the next and a
        # frame dropped or repeated shows in audio.bin.
        command += ["-f", "lavfi", "-i",
                    f"sine=frequency=440:sample_rate={AUDIO_RATE}:duration={frames / fps}"]
    command += ["-c:v", "libx264", "-pix_fmt", "yuv420p"]
    command += ["-bf", "2", "-b_strategy", "0"] if bframes else ["-bf", "0"]
    if audio:
        command += ["-c:a", "aac", "-b:a", "64k"]
    command += [str(path)]
    subprocess.run(command, input=frame * frames, check=True)

    if bframes and not stored_out_of_order(path):
        raise SystemExit(f"{path}: asked for B-frames, but the samples came out in order")

def probe_packets(path: Path, stream: str, entries: str) -> list[list[str]]:
    listed = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", stream,
         "-show_entries", f"packet={entries}", "-of", "csv=p=0", str(path)],
        capture_output=True, text=True, check=True,
    ).stdout
    return [line.strip().rstrip(",").split(",") for line in listed.splitlines() if line.strip()]

def stored_out_of_order(path: Path) -> bool:
    """Whether any video sample is shown at a different time from when it is decoded."""
    return any(pts != dts for pts, dts in probe_packets(path, "v:0", "pts,dts"))

def audio_frames(path: Path) -> list[dict]:
    """The audio track's frames as stored: position and bytes."""
    # Positions relative to the first video sample, as SPEC 8.1 measures both tracks.
    video_start = min(float(fields[0]) for fields in probe_packets(path, "v:0", "pts_time"))
    frames = []
    for pts_time, size, pos in probe_packets(path, "a:0", "pts_time,size,pos"):
        frames.append({"t": round((float(pts_time) - video_start) * 1_000_000),
                       "size": int(size), "pos": int(pos)})

    data = path.read_bytes()
    for frame in frames:
        frame["data"] = data[frame["pos"]:frame["pos"] + frame["size"]]
    return frames

# --- what the specification requires --------------------------------------------------

MATCH_WINDOW_US = 10_000

def chosen_sample(samples, time_us):
    """SPEC 6: nearest usable sample, strictly inside the window, earlier wins a tie.

    Written out here from the specification rather than called from the program, so that
    the two are independent statements of the same rule.
    """
    usable = sorted(
        (s for s in samples if s["usable"]), key=lambda s: s["t"]
    )
    if not usable:
        return None

    best = min(usable, key=lambda s: (abs(s["t"] - time_us), s["t"]))
    if abs(best["t"] - time_us) >= MATCH_WINDOW_US:
        return None
    return best

def marker_center(sample, width, height, radius):
    """SPEC 7.2: the gaze position scaled by the frame, to the nearest pixel."""
    return (round(sample["x"] * width), round(sample["y"] * height))

# --- building one case ----------------------------------------------------------------

def write_case(name, *, description, schema, samples, events, width=160, height=120,
               frames=10, fps=30, radius=20, thickness=6, origin_us=1_000_000_000,
               expect=None, file_order=None, start=None, stop=None, expect_frames=None,
               audio=False, bframes=False):
    """Write one case: a recording, and what the specification requires from it.

    `expect` states, for the frames the case exists to pin, whether a marker is required
    there. It is checked against what the rules produce. A case whose point has drifted
    away -- because a timing changed, or a sample moved -- then fails to build rather
    than quietly passing forever while testing nothing. Its keys count output frames, so
    on a snippet frame 0 is the snippet's first frame.

    `file_order` reorders the records as they are written without touching the rules,
    which is how a recording whose samples are out of order is built.

    `start` and `stop` are seconds, and make the case a snippet. `expect_frames` says
    how many frames the snippet should come to, so a case whose bounds stop landing
    where the case meant them to fails to build.
    """
    case = CASES / name
    if case.exists():
        shutil.rmtree(case)
    (case / "recording").mkdir(parents=True)
    (case / "expected").mkdir(parents=True)

    recording = case / "recording"
    (recording / "glassesdata.proto").write_text(schema)

    # Timestamps are absolute on the recording's own clock, as they are in a real one.
    written = list(samples) if file_order is None else [samples[i] for i in file_order]
    (recording / "gaze2d.pb.gz").write_bytes(
        gzipped(delimited([gaze_record(origin_us + s["t"], s["x"], s["y"],
                                       s.get("encoded_valid", s["usable"]))
                           for s in written]))
    )
    (recording / "glassesevents.pb.gz").write_bytes(
        gzipped(delimited([event_record(origin_us + t, f) for t, f in events]))
    )
    scene_video(recording / "scenevideo.mp4", width, height, frames, fps, audio=audio, bframes=bframes)

    arguments = f"--radius\n{radius}\n--thickness\n{thickness}\n"
    if start is not None:
        arguments += f"--start\n{start}\n"
    if stop is not None:
        arguments += f"--stop\n{stop}\n"
    (case / "args").write_text(arguments)

    # The frame times a container at this rate holds, which is what the tool will read.
    frame_times = [round(i * 1_000_000 / fps) for i in range(frames)]

    # SPEC 8.1: half-open. At or after the start, strictly before the stop, so a frame
    # lying exactly on the stop is out. A stop past the end of the recording takes
    # nothing away, which is what clamping it amounts to here.
    start_us = None if start is None else round(start * 1_000_000)
    stop_us = None if stop is None else round(stop * 1_000_000)
    included = [i for i, t in enumerate(frame_times)
                if (start_us is None or t >= start_us) and (stop_us is None or t < stop_us)]
    if not included:
        raise SystemExit(f"{name}: those bounds leave no frames")

    if expect_frames is not None and len(included) != expect_frames:
        raise SystemExit(
            f"{name}: the snippet comes to {len(included)} frames, "
            f"but the case exists to show {expect_frames}"
        )

    # SPEC 8.1: the clip is zero-based, measured from its own first video frame.
    origin = frame_times[included[0]]

    markers = []
    for position, index in enumerate(included):
        # The frame's time in the original recording, never its time in the snippet.
        # Matching on the snippet's timeline would move every marker by the start
        # offset, which SPEC 8.1 calls the most likely error in the whole section.
        sample = chosen_sample(samples, frame_times[index])
        if sample is None:
            markers.append(f"{position} none")
        else:
            x, y = marker_center(sample, width, height, radius)
            markers.append(f"{position} center {x} {y} radius {radius} thickness {thickness}")

    for index, wanted in (expect or {}).items():
        got = "none" if markers[index].endswith("none") else "marked"
        if got != wanted:
            raise SystemExit(
                f"{name}: frame {index} works out {got}, but the case exists to show {wanted}"
            )

    (case / "expected" / "markers.txt").write_text("\n".join(markers) + "\n")
    (case / "expected" / "video.txt").write_text(
        "\n".join(str(frame_times[i] - origin) for i in included) + "\n"
    )
    if audio:
        # SPEC 8.1: audio frames from the first one beginning at or after the clip origin,
        # each moved by the same offset as the video, bytes untouched. Strictly before the
        # stop, like the video.
        kept = [f for f in audio_frames(recording / "scenevideo.mp4")
                if f["t"] >= origin and (stop_us is None or f["t"] < stop_us)]
        (case / "expected" / "audio.txt").write_text(
            "".join(f"{f['t'] - origin}\n" for f in kept)
        )
        (case / "expected" / "audio.bin").write_bytes(b"".join(f["data"] for f in kept))

    (case / "case.md").write_text(description)

    marked = sum(1 for m in markers if "center" in m)
    clip = "" if len(included) == frames else f" of {frames}"
    print(f"  {name}: {len(included)}{clip} frames, {marked} marked")

# --- the cases ------------------------------------------------------------------------

def steady_samples(count, *, spacing_us, valid_from=None, valid_to=None):
    """Samples at a regular spacing, drifting across the middle of the frame.

    Kept well inside the frame so the whole marker is visible. A marker clipped by an
    edge has a visible centroid that is not its center, which is a separate thing to
    check and has a case of its own.
    """
    samples = []
    for i in range(count):
        usable = True
        if valid_from is not None and valid_to is not None:
            usable = not (valid_from <= i < valid_to)
        samples.append({"t": i * spacing_us, "x": 0.3 + (i * 0.015), "y": 0.5,
                        "usable": usable})
    return samples

COLLECTING_STARTED = 4
COLLECTING_STOPPED = 5

def main():
    if shutil.which("ffmpeg") is None:
        sys.exit("ffmpeg is needed to build the cases' scene videos")

    CASES.mkdir(parents=True, exist_ok=True)
    print("building cases")

    # The two schema generations, given the same gaze bytes. Some samples carry no
    # validity field: under the newer schema that means invalid, under the older it means
    # the concept does not exist. The same recording therefore has different correct
    # output, which is the whole reason the schema is read from the recording.
    shared = steady_samples(20, spacing_us=8_000, valid_from=6, valid_to=11)

    write_case(
        "validity-declared",
        description=(
            "# validity-declared\n\n"
            "Pins SPEC 4 and 6. The schema declares gaze validity, so a sample carrying no\n"
            "validity field is invalid, and frames whose nearest sample is one of those carry\n"
            "no marker.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=shared,
        events=[(0, COLLECTING_STARTED), (400_000, COLLECTING_STOPPED)],
    )

    write_case(
        "validity-absent",
        description=(
            "# validity-absent\n\n"
            "Pins SPEC 4 against the same gaze bytes as validity-declared. This schema does\n"
            "not declare validity, so the concept does not exist for this recording and every\n"
            "sample is usable. Every frame is marked, where the other case leaves some bare.\n"
        ),
        schema=SCHEMA_WITHOUT_VALIDITY,
        samples=[{**s, "usable": True} for s in shared],
        events=[(0, COLLECTING_STARTED), (400_000, COLLECTING_STOPPED)],
    )

    # A recording that ends without saying so, which real ones do.
    write_case(
        "no-collecting-stopped",
        description=(
            "# no-collecting-stopped\n\n"
            "Pins SPEC 5.1. The recording has no collecting-stopped event, and one event with\n"
            "no variant set at all. Neither is an error, and duration comes from the media.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=steady_samples(20, spacing_us=8_000),
        events=[(0, COLLECTING_STARTED), (200_000, None)],
    )

    # Frame times at 30 a second, which the cases below place samples against.
    frame_us = [round(i * 1_000_000 / 30) for i in range(10)]

    # SPEC 6: the window is exclusive. A sample exactly the window away is too far, and
    # one a microsecond nearer is not. The difference between the two is one microsecond
    # in the recording and a marker or no marker in the output.
    write_case(
        "match-window-boundary",
        description=(
            "# match-window-boundary\n\n"
            "Pins SPEC 6's window. Frame 1's only nearby sample sits exactly 10 000 us away\n"
            "and must be rejected; frame 2's sits 9 999 us away and must be accepted. Frame 3's\n"
            "is 10 000 us away on the later side, which is equally too far.\n\n"
            "The two differ by a single microsecond, so a window applied inclusively rather\n"
            "than exclusively marks frame 1 and fails here.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=[
            {"t": frame_us[0], "x": 0.30, "y": 0.5, "usable": True},
            {"t": frame_us[1] - 10_000, "x": 0.40, "y": 0.5, "usable": True},
            {"t": frame_us[2] - 9_999, "x": 0.50, "y": 0.5, "usable": True},
            {"t": frame_us[3] + 10_000, "x": 0.60, "y": 0.5, "usable": True},
        ],
        events=[(0, COLLECTING_STARTED), (400_000, COLLECTING_STOPPED)],
        expect={0: "marked", 1: "none", 2: "marked", 3: "none"},
    )

    # SPEC 6: when two samples are equally close, the earlier one is taken. Their
    # positions differ, so which was chosen is visible in the output rather than inferred.
    write_case(
        "equidistant-tie",
        description=(
            "# equidistant-tie\n\n"
            "Pins SPEC 6's tie-break. Two samples sit 5 000 us either side of frame 3, so\n"
            "neither is nearer. The earlier one wins, and the two are at different positions,\n"
            "so the choice shows in where the marker lands rather than only in whether one is\n"
            "drawn. Taking the later sample puts it 16 pixels away.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=[
            {"t": frame_us[3] - 5_000, "x": 0.30, "y": 0.5, "usable": True},
            {"t": frame_us[3] + 5_000, "x": 0.40, "y": 0.5, "usable": True},
        ],
        events=[(0, COLLECTING_STARTED), (400_000, COLLECTING_STOPPED)],
        expect={3: "marked"},
    )

    # Samples arriving out of order is a property of the file, not of the rules: the same
    # recording written backwards must give the same output.
    ordered = [
        {"t": frame_us[i], "x": 0.30 + (i * 0.05), "y": 0.5, "usable": True}
        for i in range(5)
    ]
    write_case(
        "samples-out-of-order",
        description=(
            "# samples-out-of-order\n\n"
            "Pins SPEC 6 against a file whose gaze records are stored newest first. Order in\n"
            "the file says nothing about order in time, and the markers must land exactly where\n"
            "they do when the same samples are stored oldest first. A reader that assumes the\n"
            "file is sorted -- by stopping at the first sample past the frame, or by keeping\n"
            "the last one seen -- marks the wrong frames here.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=ordered,
        file_order=list(reversed(range(len(ordered)))),
        events=[(0, COLLECTING_STARTED), (400_000, COLLECTING_STOPPED)],
        expect={0: "marked", 1: "marked", 2: "marked", 3: "marked", 4: "marked"},
    )

    # A marker on exactly one frame, which is what makes a leaked one visible.
    #
    # A decoder hands out a picture it goes on holding as a reference. Compositing writes
    # into the picture it is given, so writing into that one edits the reference, and
    # every later frame predicted from it inherits a ghost of the marker. The scene here
    # is unchanging, so a later frame's prediction is a straight copy of frame 1 and the
    # ghost arrives at full strength rather than faintly.
    #
    # Frame 1 rather than frame 0, so that frame 0 shows nothing leaks backwards either.
    # The marker is large because the point is the area it covers, not where it sits.
    write_case(
        "single-frame-marker",
        description=(
            "# single-frame-marker\n\n"
            "Pins SPEC 7.3 against the defect it exists to prevent. One sample sits on frame\n"
            "1 and nothing else is within the window, so frame 1 carries a marker and the nine\n"
            "others carry none.\n\n"
            "A decoder keeps the pictures it hands out as references for the frames that\n"
            "follow. Compositing into one of those edits a reference, and every frame\n"
            "predicted from it inherits the marker. The scene never changes, so frames 2 to 9\n"
            "are predicted straight from frame 1 and would each show the whole marker.\n\n"
            "Remove the copy that source.cpp takes before compositing and this case fails on\n"
            "eight frames at once.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=[{"t": frame_us[1], "x": 0.30, "y": 0.5, "usable": True}],
        events=[(0, COLLECTING_STARTED), (400_000, COLLECTING_STOPPED)],
        radius=40,
        thickness=12,
        expect={0: "none", 1: "marked", 2: "none", 5: "none", 9: "none"},
    )

    # --- trimming, SPEC 8.1 ---------------------------------------------------------
    #
    # One sample on each frame, drifting steadily across the frame, so that every frame
    # of a snippet is marked and the marker's place says which frame it came from. A
    # snippet that keeps the wrong frames, or the right frames in the wrong order, puts
    # a marker somewhere these cases do not expect.
    on_frames = [
        {"t": frame_us[i], "x": 0.20 + (i * 0.06), "y": 0.5, "usable": True}
        for i in range(10)
    ]
    whole = [(0, COLLECTING_STARTED), (400_000, COLLECTING_STOPPED)]

    write_case(
        "trim-start-only",
        description=(
            "# trim-start-only\n\n"
            "Pins SPEC 8.1 with a start and no stop. The start is 0.1 s, which is exactly\n"
            "frame 3, so the snippet runs from frame 3 to the end of the recording and holds\n"
            "seven frames. An omitted stop means the end of the recording, not nothing.\n\n"
            "The snippet is zero-based: its first frame is at 0 and the intervals after it are\n"
            "the recording's own.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=on_frames,
        events=whole,
        start=0.1,
        expect_frames=7,
        expect={0: "marked", 6: "marked"},
    )

    write_case(
        "trim-stop-only",
        description=(
            "# trim-stop-only\n\n"
            "Pins SPEC 8.1 with a stop and no start. The stop is 0.12 s, which falls between\n"
            "frame 3 at 0.1 s and frame 4 at 0.133 s, so the snippet holds frames 0 to 3.\n"
            "An omitted start means the beginning of the recording.\n\n"
            "The snippet starts where the recording does, so its origin is zero and its\n"
            "timestamps are the recording's own.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=on_frames,
        events=whole,
        stop=0.12,
        expect_frames=4,
        expect={0: "marked", 3: "marked"},
    )

    write_case(
        "trim-start-and-stop",
        description=(
            "# trim-start-and-stop\n\n"
            "Pins SPEC 8.1 with both bounds. From 0.1 s to 0.2 s, which is frame 3 up to but\n"
            "not including frame 6, so the snippet holds frames 3, 4 and 5.\n\n"
            "Both bounds apply at once and independently. A reader that took the stop as a\n"
            "length rather than a position would keep frames 3 to 8 instead.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=on_frames,
        events=whole,
        start=0.1,
        stop=0.2,
        expect_frames=3,
        expect={0: "marked", 2: "marked"},
    )

    write_case(
        "trim-start-between-frames",
        description=(
            "# trim-start-between-frames\n\n"
            "Pins SPEC 8.1's frame accuracy. The start is 0.05 s, which is no frame at all: it\n"
            "falls between frame 1 at 0.033 s and frame 2 at 0.067 s. The first frame at or\n"
            "after it is frame 2, so the snippet holds eight frames.\n\n"
            "The start is not rounded back to a frame, and not rounded back to a key frame\n"
            "either. Rounding back to frame 1 gives nine frames; rounding back to the key\n"
            "frame at the start of the recording gives ten.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=on_frames,
        events=whole,
        start=0.05,
        expect_frames=8,
        expect={0: "marked", 7: "marked"},
    )

    write_case(
        "trim-frame-on-stop",
        description=(
            "# trim-frame-on-stop\n\n"
            "Pins the half-open interval of SPEC 8.1. The stop is 0.2 s and frame 6 lies\n"
            "exactly there, so frame 6 is excluded and the snippet holds frames 0 to 5.\n\n"
            "This is exact rather than near: the container's timebase is 1/15360, and frame\n"
            "6 sits at 3072 ticks, which is 0.2 s to the tick. An interval closed at the top\n"
            "keeps frame 6 and fails here on the frame count.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=on_frames,
        events=whole,
        stop=0.2,
        expect_frames=6,
        expect={0: "marked", 5: "marked"},
    )

    write_case(
        "trim-stop-past-end",
        description=(
            "# trim-stop-past-end\n\n"
            "Pins SPEC 8.1's clamping. The recording lasts a third of a second and the stop is\n"
            "5 s, so the stop is clamped to the end and the snippet is the whole recording:\n"
            "ten frames.\n\n"
            "A stop past the end is not an error and does not pad the output. Refusing it, or\n"
            "writing frames that do not exist, fails here.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=on_frames,
        events=whole,
        stop=5,
        expect_frames=10,
        expect={0: "marked", 9: "marked"},
    )

    # Gaze positions that alternate between the two sides of the frame on consecutive
    # frames. The snippet starts three frames in, and three is odd, so re-basing the
    # matching clock would swap every marker to the other side of the frame -- 96 pixels,
    # against a tolerance of three.
    alternating = [
        {"t": frame_us[i], "x": 0.80 if i % 2 else 0.20, "y": 0.5, "usable": True}
        for i in range(10)
    ]

    write_case(
        "trim-clock-not-rebased",
        description=(
            "# trim-clock-not-rebased\n\n"
            "Pins the warning in SPEC 8.1: trimming changes which frames are written and what\n"
            "timestamps they carry, and changes nothing about which gaze sample belongs to a\n"
            "frame. Frames are matched on their time in the original recording.\n\n"
            "Gaze alternates between x=0.2 and x=0.8 from one frame to the next, and the\n"
            "snippet starts at 0.1 s, which is three frames in. Matching on the snippet's own\n"
            "timeline would look each frame up three frames early, and because three is odd\n"
            "every marker would come back on the far side of the frame: 32 pixels where 128 is\n"
            "required, and back again.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=alternating,
        events=whole,
        start=0.1,
        expect_frames=7,
        expect={0: "marked", 6: "marked"},
    )

    # Recordings whose scene video the glasses would write differently, or that carry
    # what the cases above leave out. The program decodes through the platform and
    # copies audio without decoding it, and these pin that neither changes the output.
    write_case(
        "audio-copied",
        description=(
            "# audio-copied\n\n"
            "Pins SPEC 8: the recording carries an AAC track, as the glasses record one, and\n"
            "the output carries the same frames, byte for byte, at the same positions. As in a\n"
            "snippet, that is every frame from the first video frame on: the encoder's priming\n"
            "frame before it is left out.\n\n"
            "Every frame has to last for some time, the last one included. A container states\n"
            "the last one's length only through the track's frame length, which a program that\n"
            "copies audio without decoding it has to read from the track's configuration;\n"
            "without it the muxer complains and the last frame lasts no time at all.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=on_frames,
        events=whole,
        audio=True,
    )

    write_case(
        "audio-trimmed",
        description=(
            "# audio-trimmed\n\n"
            "Pins SPEC 8.1 for audio. From 0.1 s to 0.2 s: audio starts with the first frame\n"
            "beginning at or after the clip origin, moved by the same offset as the video, and\n"
            "stops before the stop.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=on_frames,
        events=whole,
        audio=True,
        start=0.1,
        stop=0.2,
        expect_frames=3,
        expect={0: "marked", 2: "marked"},
    )

    write_case(
        "stored-out-of-order",
        description=(
            "# stored-out-of-order\n\n"
            "Pins SPEC 8 for video stored with B-frames: frames predicted from later ones, so\n"
            "the file keeps samples in a different order from the one they are shown in. The\n"
            "glasses do not record that way, but nothing rules it out.\n\n"
            "Every frame keeps its own position, in presentation order, and is matched to gaze\n"
            "at that position. Gaze alternates sides from frame to frame, so a frame matched at\n"
            "its position in storage order rather than its own lands on the far side.\n"
        ),
        schema=SCHEMA_WITH_VALIDITY,
        samples=alternating,
        events=whole,
        bframes=True,
    )

if __name__ == "__main__":
    main()
