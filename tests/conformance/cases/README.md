# Conformance cases

Each subdirectory here is one case. A case is a complete recording directory plus the
output the tool is required to produce from it, and the case name states what it pins.

    cases/
      <case-name>/
        recording/        a complete recording directory, exactly as SPEC.md §2 requires
        expected/
          frames/         one lossless image per output frame, in order
          markers.txt     expected marker geometry per frame, or "none"
          video.txt       expected video timestamps, one per line
          audio.txt       expected audio timestamps, one per line
          audio.bin       expected audio payload bytes, if the case has audio
        case.md           what this case pins, and which SPEC.md sections
        args              optional; command-line arguments, one per line

## How outputs are compared

**Never by comparing encoded video bytes.** Encoded output differs by encoder, encoder
version, build configuration and platform, and this tool deliberately uses a different
encoder on each platform. A byte comparison of encoded video would fail everywhere for
reasons that have nothing to do with correctness, and the temptation would then be to
weaken the corpus rather than fix the comparison.

Video is compared after decoding, at two levels.

**Marker geometry — the level that carries the meaning.** Locate the marker in each
decoded frame and compare where it is and how big it is against `markers.txt`. A frame
expected to carry no marker must contain none. This is what the specification actually
requires, it is robust to any encoder, and a failure names the defect directly: the
marker is in the wrong place, the wrong size, or absent.

Four things are measured, and none of them at the extremes of the marker's pixels. The
center is their centroid. The outer edge, the inner edge and the middle of the ring are
the ninety-eighth, second and fiftieth percentiles of their distance from that centroid.

The furthest pixel from the center is the worst available estimate of a ring's outer
edge, because one pixel decides it. A lossy encoder leaves the occasional stray red
pixel outside the ring, and on Windows one such pixel on one frame reported a radius of
29.3 for a ring that was drawn perfectly. A percentile ignores that tail. It is also
nearer the truth: chroma is stored at half resolution, so a hard colored edge spreads
about two pixels either way, which moves the extremes about two pixels but the
ninety-eighth percentile about one.

So the tolerances here are tighter than the extremes could support, not looser. The
middle of the ring is the steadiest of the four and catches a marker two pixels too
large, which measuring the extremes did not.

**Pixel fidelity — a guard against gross corruption.** Compare each decoded frame
against the picture it should be, requiring the mean absolute per-channel difference to
stay under a small threshold and no single pixel to exceed a larger one.

That picture is **built from `markers.txt` and the flat scene**, not stored alongside
it. The scene is one color and the marker's geometry is already written down there, so
storing images as well would state the same expectation twice and leave two things to
keep in step. Nothing is read back through a lossy codec, which is the property that
mattered about storing them.

A band two pixels either side of each ring edge is not judged. The edge falls between
pixels and §7.1 does not say which side a straddling pixel belongs to, so pinning it
would record one encoder's rounding as the rule.

The thresholds come from the encoders, not from taste. On flat gray, ffmpeg's worst
pixel is 15 levels out, and a baseline-only encoder measured alongside it reached 74. So this catches a plane indexed with the
wrong stride, a channel pair swapped, opacity compounding over a subsampled plane — and
it is **not** sensitive enough to see a marker leaking faintly into a frame that should
carry none, because an encoder's own noise on flat gray can be larger than such a leak. That
defect gets the case below that compares two transcodes of one recording against each
other, which cancels the encoder instead of tolerating it.

**Timestamps are compared numerically**, per SPEC.md §8.2 — within one tick, with the
error no larger at the end than at the start. They are stored as text, one per line, so
that a change to expected timing is legible in a diff. Frame count and ordering must
match exactly.

**Audio is compared byte-for-byte.** Audio is copied rather than re-encoded (SPEC.md
§8), so its payload is expected to be identical and the comparison should be strict.
Only its timestamps get the §8.2 tolerance.

## Rules

**Cases are small and synthetic.** A few frames, hand-built sidecars, a tiny frame
size. They are read in code review, so they must be reviewable — a case nobody can
read is a case nobody can check.

**Sidecar files are committed as the raw compressed bytes the tool will read.** Never
as JSON or any other converted intermediate. Conversion through JSON destroys the
distinction between an absent field and a field holding its type's default value,
which several specification clauses depend on.

**Every case carries its own schema.** A case's recording includes the schema file for
that case, and cases deliberately exist for more than one schema generation. A case
must never rely on a schema from elsewhere in the tree.

**`case.md` names the sections it pins.** If a case exists for a reason that is not
written down, that reason is lost the first time the case fails.

**Expected output is derived from the specification, not from the tool.** Generate it
from the case's inputs by reasoning about what SPEC.md requires — `markers.txt` and
the timestamp files are computed, not captured. Recording the tool's own output as the
expected result proves only that the tool is consistent with itself.

## Changing an expected output

An expected output is changed only when the specification changes, and in the same
commit as the specification change.

Adjusting an expected output to match new behavior, on its own, is how a corpus
stops meaning anything. This applies with particular force to the tolerances above:
widening a threshold until a case passes converts a real failure into a permanent
blind spot.

## Coverage the corpus must reach

Cases are needed for, at minimum:

- both schema generations: one whose schema declares gaze validity, one whose does not
- gaze samples that decode to invalid, and the frames that consequently carry no marker
- gaze samples timestamped before the recording origin
- a gaze sample exactly 10 000 microseconds from a frame — which must be rejected
- two gaze samples exactly equidistant from a frame — the earlier must win
- gaze samples out of order in the file, which must still match correctly
- a gaze position outside the frame, producing a clipped marker
- a thickness greater than or equal to the radius, producing a filled disc
- a recording with no "collecting stopped" event
- a truncated sidecar stream
- a recording reporting dropped frames, exercising SPEC.md §5.3
- a recording with no audio track
- a marker on one frame only *(single-frame-marker)*, with the frames after it the same as the same
  recording transcoded without any marker. Compositing writes into decoded frames, and
  a decoder hands out pictures it still holds as references: writing into one leaks the
  marker into every frame predicted from it, faintly enough to look like an encoder
  artifact rather than a defect
- a marker whose expected geometry is recoverable unambiguously, to validate the
  geometry comparison itself against a case whose answer is known by construction
- a snippet with a start time only, a stop time only, and both (SPEC.md 8.1)
  *(trim-start-only, trim-stop-only, trim-start-and-stop)*
- a start time falling between two frames, to pin frame-accurate trimming
  *(trim-start-between-frames)*
- a frame lying exactly on the stop time, which must be excluded
  *(trim-frame-on-stop)*
- a stop time beyond the end of the recording, which must be clamped
  *(trim-stop-past-end)*
- an untrimmed transcode whose output timestamps track the input's within one tick on
  both tracks, with the error no larger at the end than at the start (SPEC.md 8.2)
- a recording whose frame interval differs measurably from the nominal rate, long
  enough that snapping to a nominal grid would show up as a clear divergence by the
  end
- a snippet whose first video frame is at exactly zero and whose audio starts at or
  after zero, never negative
- a snippet where the same offset is provably applied to both tracks: audio and video
  keep their original relative alignment
- a snippet whose markers prove the matching clock was not re-based: a case where a
  marker visibly moves if frame times are taken from the trimmed timeline instead of
  the original recording *(trim-clock-not-rebased)*
