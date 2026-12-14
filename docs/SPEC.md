# Specification: gaze marker overlay

This document defines the required behavior of `glasses-gaze-overlay` completely
enough to implement it. It is written in terms of inputs and outputs only.

Where this document is ambiguous, incomplete, or contradicted by the conformance
corpus, raise an issue against this document.

## 1. Scope

The tool reads complete recording directories and, for each one, writes a new video
file in which a marker has been drawn at the wearer's gaze position on every frame
where a gaze position is known.

It is a batch, non-interactive command-line tool. It does not stream, serve, or
display anything.

## 2. Input

The only accepted input is a **recording directory**. Individual media files are not
accepted, because the tool cannot interpret a video without the sidecar data that
accompanies it.

A recording directory must contain:

| File | Contents |
| --- | --- |
| `scenevideo.mp4` | H.264 video, optionally with an AAC audio track |
| `gaze2d.pb.gz` | gzip-compressed, length-delimited protobuf gaze samples |
| `glassesevents.pb.gz` | gzip-compressed, length-delimited protobuf recording events |
| `glassesdata.proto` | the protobuf schema describing the two files above |

Any other files in the directory are ignored. In particular, no other sidecar stream
is read, and none is required.

A directory missing any of the four files above is rejected with a message naming the
missing file.

### 2.1 Length-delimited protobuf streams

Each `.pb.gz` file is gzip-compressed. The decompressed bytes are a sequence of
records, each encoded as a protobuf varint giving the record's length in bytes,
followed by exactly that many bytes of message payload. The sequence ends at
end-of-stream.

A record whose declared length exceeds the bytes remaining is a truncated stream: the
records read so far are kept and the truncation is reported as a warning, not an
error. Recordings do end abruptly.

## 3. Schema interpretation

**The bundled `glassesdata.proto` is the schema for that recording, and the only
schema used to interpret it.** Recordings and schemas are delivered as a pair; older
recordings carry older schemas that differ materially from newer ones.

Requirements:

- Parse `glassesdata.proto` from the recording directory at run time.
- The tool must contain **no built-in, embedded, or fallback schema**. A missing or
  unparseable schema is a hard failure for that recording. Falling back to a
  compiled-in schema is prohibited: it produces confident, wrong output rather than
  an error.
- Resolve every message and field **by name** against the parsed schema. Field
  numbers must not be hardcoded.
- If the schema does not declare a message or field the tool requires, fail that
  recording and name what was missing.

The schema is self-contained: it declares no imports.

### 3.1 What the tool reads

From the parsed schema, the tool requires:

- a gaze sample message with an integer microsecond timestamp field and a
  two-component gaze position, each component a float;
- an event message with an integer microsecond timestamp field and a set of
  mutually exclusive event variants, among them a "collecting started" variant.

Field and message names are read from the bundled schema, so this document does not
fix them. What matters is that the tool locates them by name and fails loudly if it
cannot.

## 4. Optional fields and default values

Protobuf omits a field from the encoding when its value equals the type's default.
For a boolean the default is `false`, so a `false` boolean is **absent from the
encoded bytes**. A singular boolean that is not declared `optional` has no presence
tracking: it decodes to `false` whether it was omitted or explicitly written, and no
"was it present" query is available.

Therefore, for any boolean the tool consults:

| The recording's own schema | Rule |
| --- | --- |
| declares the field | read the value; `false` means false |
| does not declare the field | the concept does not exist for this recording |

This must be implemented as a **schema lookup followed by an ordinary read**. It must
not be implemented by inspecting whether the field appeared in the encoded bytes.
Both approaches happen to agree on current data, but only the first answers a
well-defined question.

Two consequences that are easy to get backwards:

- A recording whose schema has **no** gaze validity field has no notion of invalid
  gaze. Every gaze sample in it is usable.
- A recording whose schema **does** declare gaze validity has samples that decode to
  `false`, and those samples are unusable — even though they still carry plausible
  coordinates.

Reading a recording through the wrong schema generation inverts this and produces
either no markers at all or markers in positions the wearer never looked at, in both
cases without any error. This is the primary reason §3 forbids a fallback schema.

## 5. Time model

All timestamps in the sidecar files are integer microseconds on a single monotonic
clock. They are not wall-clock times and they do not start at zero.

### 5.1 Recording origin

The **origin** is the timestamp of the "collecting started" event in
`glassesevents.pb.gz`. The first video sample corresponds exactly to the origin.

If no "collecting started" event is present, the recording is rejected.

An event record whose variant is unset is skipped without error. A recording with no
"collecting stopped" event is **not** an error, and duration must never be derived
from a start/stop event pair — it comes from the media.

### 5.2 Frame times

For a video sample at position `P` on the container timeline, expressed in
microseconds relative to the first sample, the frame's capture time is
`origin + P`.

### 5.3 A known offset in the container timeline

In recordings produced to date, each video sample's stored duration is the interval
that **ended** at that sample, whereas a container sample duration denotes the
interval to the **next** sample. The first sample carries a synthetic nominal
duration `D0` instead of a measured one.

The stored timeline therefore lags the true capture timeline by one sample, and the
true relative capture time of sample `N` is:

    true(N) = stored_position(N + 1) - D0

with `true(0) = 0`.

Required behavior:

- Under a constant frame interval the discrepancy is bounded by the difference
  between the nominal and actual interval — tens of microseconds, far inside the
  matching window of §6 — and correcting it is unnecessary.
- Where the recording reports dropped frames, the discrepancy at each irregular
  interval reaches a full frame interval. In that case apply the correction above.
- The final sample has no successor. Use the preceding interval in place of the
  missing one, and treat this as a defined case rather than an error.

The conformance corpus pins this behavior. Do not attempt to infer it from a
recording without a corpus entry to check against.

## 6. Selecting a gaze sample for a frame

Given the frame's capture time `t`:

1. Take all gaze samples that are **usable**: the coordinates are finite, and — where
   the recording's schema declares gaze validity per §4 — the sample is valid.
2. Sort usable samples by timestamp, ascending. **Do not assume the file is ordered.**
   Sort explicitly, before any search.
3. Choose the sample whose timestamp is nearest to `t`.
4. If two samples are exactly equidistant, choose the **earlier** one.
5. If the chosen sample's timestamp differs from `t` by **10 000 microseconds or
   more**, there is no gaze position for this frame. The comparison is strict: a
   difference of exactly 10 000 microseconds is rejected.

No interpolation. A frame's marker position is always the position of a single
recorded sample. Interpolating between samples is out of scope for this version, and
if it is ever added it must not interpolate across an unusable sample.

Gaze samples may precede the origin, giving negative relative times. This is normal
and such samples must be neither clamped nor discarded.

The frame's capture time is always its time in the original recording, even when the
output has been trimmed and re-based per §8.1.

Frames with no gaze position are written through **unmarked**. This is not an error
and must not be logged per frame; a proportion of frames legitimately have no usable
gaze, corresponding to blinks and periods of tracking loss.

## 7. The marker

### 7.1 Geometry

The marker is a ring: an annulus centered on the gaze position, of configurable outer
`radius` and `thickness`, filled between the inner edge at `radius - thickness` and
the outer edge at `radius`. The inner edge is clamped at zero, so a thickness greater
than or equal to the radius produces a filled disc.

A radius, thickness, or opacity of zero draws nothing.

### 7.2 Position

Gaze coordinates are normalized to the frame, with `(0, 0)` at the top-left and
`(1, 1)` at the bottom-right. The center in pixels is the coordinate multiplied by
the frame's width and height.

**Frame dimensions must be read from the frame.** They must not be assumed or
compiled in; recordings exist at more than one resolution.

A gaze position outside the frame is legitimate and must not be clamped. The marker
is clipped to the frame, so a marker near or beyond an edge appears partially. A
marker entirely outside the frame draws nothing.

Non-finite coordinates draw nothing, per §6.

### 7.3 Rendering

Render the marker once as an RGBA image and composite it onto the frame, rather than
writing into the frame's color planes directly.

This is a requirement, not a suggestion. Direct plane manipulation invites three
specific defects: applying a color-space conversion by hand, indexing a subsampled
plane with the wrong row stride, and blending a subsampled sample once per full-
resolution pixel so that its opacity compounds.

The marker color is specified in sRGB. Conversion into the video's color space is
the compositor's responsibility. Exact pixel-level equivalence with any other tool is
not a goal; the conformance corpus defines the expected output.

Edges are not antialiased.

### 7.4 Defaults

| Property | Default |
| --- | --- |
| radius | 60 pixels |
| thickness | 10 pixels |
| color | red |
| opacity | fully opaque |

All four are configurable. Radius and thickness are in pixels and are not scaled by
frame size.

## 8. Output

For each input recording, one video file containing the original video with markers
composited in.

Unless an output path is given, the file is written **beside the recording directory,
not inside it** — a recording is input and must not accumulate output. The default name
derives from the recording's own directory name, suffixed to say what it is, and a clip
additionally carries its interval so that several clips from one recording do not
collide. Given a recording directory `R`, the defaults are

    R-gaze-overlay.mp4                  a full transcode
    R-gaze-overlay-<start>-<stop>.mp4   a clip, times as given, seconds

An explicit output path overrides this, and is read as a place or as a file:

- **A place** when it is already a directory, when it was written with a trailing
  separator, or when it carries no extension and does not yet exist. The default name is
  used inside it. That last case is what someone means by naming somewhere to put things;
  read as a file name it would quietly produce a file with no extension.
- **A file** otherwise, used verbatim.

A destination directory that does not exist is created. Naming an output is a statement
of where the result should go, and refusing because the directory is not there yet asks
for something the reader has already said they want. If it cannot be created, that is
reported before the recording is read, rather than after part of it has been decoded and
encoded.

- **Video is re-encoded.** Compositing precludes copying the encoded stream, so some
  generation loss is unavoidable.

  Encoder settings are configurable, and **the defaults target the source** rather than
  a fixed setting. A fixed default would be wrong in both directions across the range of
  recordings.

  The **bitrate** is measured from the video stream's own packet sizes — not from the
  file's size, which also counts the audio track and the container — and encoded above
  it by a margin of 1.5. The available encoders are no more efficient per bit than
  whatever produced the source, and a second encode spends bits on the first one's
  artifacts as well as on the picture, so matching the source's bitrate exactly would
  lose quality. The margin is where the returns flatten: measured against two
  recordings, one at 4.8 Mbit/s and one at 11.7 Mbit/s, it reaches 0.976 and 0.985 SSIM
  against their own sources, where 1.0 would be an identical picture. A third more bits
  again gains under 0.01, and double the bits under 0.015.

  A consequence of the margin is that the default output file is around 50% larger on
  disk than the recording it came from. `--match-size` (§11) drops the margin and aims
  at the source's own measured rate instead, which brings the output back to about the
  size of the recording, at the cost of the quality the margin exists to protect: the
  output loses the sharpness of a video re-encoded at its own rate, since the encoder
  has to spend bits describing the first encoder's artifacts as well as the picture.
  This is a deliberate override for a run where disk space outweighs picture quality,
  not a correction to the default.

  The floor that applies to the default does not apply when matching, since raising the
  rate above the source's own is the one thing that option asks not to do. How near the
  size lands is up to the encoder, which aims at a rate rather than hitting it.

  `--match-size` and `--bitrate` both set the rate. Giving both is an error rather than
  a precedence rule: they state different rates, and quietly honouring one leaves the
  reader believing the other took effect.

  The **key frame interval** follows the source's own average spacing, so that the
  output can be seeked as closely as the input. It is a limit and not a spacing: every
  encoder treats it as a maximum and may place more key frames where the picture changes.
  Only that limit is set, and only through an option every candidate encoder
  understands; the finer key frame controls belong to particular encoders and naming one
  would fail on a machine that offered a different one.
- **Audio is copied, not re-encoded.** If the input has no audio track, the output
  has none.
- **Timestamps are carried over, not regenerated.** The output frame count equals the
  input frame count, and each sample keeps the position it had in the input, on both
  tracks. See §8.2 for how exactly.

  What is prohibited is *reconstructing* a timeline — deriving positions from a
  nominal frame rate, or from any assumption about regular spacing. The recorded
  intervals are not regular and their irregularity is real data.
- Output is written **atomically**: write to a temporary path in the destination
  directory and rename into place on success. A failed or interrupted run must never
  leave a partial output file at the final path.
- An existing output file is not overwritten unless explicitly requested.

### 8.1 Trimming: start and stop times

When processing a **single** recording, an optional start time and stop time restrict
the output to a portion of the recording, producing a snippet.

- Both are optional and independent. An omitted start means the beginning of the
  recording; an omitted stop means the end.
- Both are expressed in **seconds from the start of the recording**, accepting a
  fractional part, and are held internally in microseconds. They are positions in the
  recording, not absolute timestamps and not wall-clock times.
- The interval is **half-open**: a frame is included when its time is greater than or
  equal to the start and strictly less than the stop. A frame lying exactly on the
  stop time is excluded.
- A stop time beyond the end of the recording is **clamped** to the end, not rejected.
- A start time at or beyond the end of the recording is an error: it would produce an
  empty output.
- A start time that is not less than the stop time is an error.

Trimming is **rejected when more than one recording is given.** The times are
positions within one specific recording and have no meaning applied to several.

#### Frame accuracy

The start time is frame-accurate. It is not rounded to a key frame. Since the video is
re-encoded (§8), the implementation decodes from the key frame at or before the start
time, discards the decoded frames preceding it, and begins encoding at the first frame
within the interval. The output begins with a key frame.

#### The matching clock is unaffected

**Gaze selection continues to use each frame's capture time in the original
recording**, exactly as §5 and §6 define it. Trimming changes which frames are
written and what timestamps they carry in the output; it does not change which gaze
sample belongs to a frame.

Deriving frame times from the trimmed output timeline instead would shift every marker
by the start offset. This is the single most likely error in implementing this
section.

#### Output timestamps

A snippet is **zero-based**. Take the timestamp of the clip's first video frame as the
**clip origin**, and subtract it from every timestamp written to the output.

The same single offset applies to **both tracks**. Subtracting a different value from
each would shift audio against video by the difference, so the offset is computed once
from the first video frame and reused for audio. Intervals within each track are
unchanged, per §8.

Consequently the first video frame is at exactly zero in the output. Subtracting a
constant introduces no error of its own; the tolerance of §8.2 applies as it does
everywhere else.

Audio, being copied rather than re-encoded, can only be cut at a frame boundary.
Include audio frames from the first one beginning **at or after** the clip origin. The
audio therefore starts at or slightly after zero — by less than one audio frame — and
never at a negative timestamp.

Taking the preceding audio frame instead would place audio before the clip origin and
so at a negative output timestamp, which containers represent only awkwardly and
players handle inconsistently. Discarding under one audio frame from the head of a
snippet is the better trade, and it keeps both tracks non-negative and in sync.

### 8.2 Timestamp accuracy

Timestamps need not be reproduced exactly. Converting between time representations
loses precision, and that is acceptable. What must survive is the timing *information*.

Required:

- **Bounded error, not accumulating.** For every sample, the difference between its
  output position and its input position must stay within one tick of the output
  timescale. That bound must hold for the last sample as tightly as for the first: an
  error that grows with sample index is a defect, however small per step.
- **Unbiased rounding.** Rounding must not be systematically directional. Truncation
  is not acceptable, because it rounds toward zero every time and so accumulates.
  Round to nearest, or carry the remainder forward and settle it on the following
  sample.
- **Real drift is retained.** The recorded frame interval is not the nominal one, and
  the difference is a property of the hardware, not noise. Over a recording of some
  minutes this amounts to seconds of divergence from a nominal timeline, so snapping
  to a nominal grid is a substantial error even though each individual step looks
  negligible.
- **Total duration preserved** within the same one-tick bound, per track.

The practical consequence: convert each absolute timestamp independently rather than
summing converted intervals. Independent conversion keeps the error bounded at half a
tick forever; summing rounded intervals accumulates it. If a representation offers
only intervals, carry the rounding remainder.

Any output timescale is acceptable provided the above holds.

## 9. Batch behavior

The tool accepts one or more recording directories.

- A directory named with `*` or `?` in its last part stands for every directory it
  matches, in name order. Shells on Unix do this before the program starts and it never
  sees a pattern; shells on Windows do not, and neither does the C runtime there, so the
  same command has to mean the same thing when it arrives whole. A trailing separator
  restricts a match to directories, as it does in a shell, and a pattern matching
  nothing fails naming the pattern rather than reporting a missing directory.
- A trailing separator is not part of a recording's name. Left on, the name of the
  default output would be empty and the file would be written inside the recording
  rather than beside it.
- Each recording is processed independently. A failure in one must not abort the
  others.
- On completion, print a summary: how many recordings succeeded, and for each failure
  the recording and a specific reason.
- Exit non-zero if any recording failed.
- Concurrency is bounded and configurable.
- The trimming options of §8.1 apply to single-recording use only and are rejected
  when several recordings are given.

## 10. Failure conditions

Fail the affected recording, with a message naming the cause:

- a required file from §2 is absent;
- `glassesdata.proto` cannot be parsed;
- the schema does not declare something the tool requires (§3.1);
- no "collecting started" event;
- the video cannot be opened or decoded;
- the output cannot be written;
- a start time is at or beyond the end of the recording, or is not less than the stop
  time (§8.1);
- a start or stop time is given together with more than one recording (§8.1).

Explicitly **not** failures: a truncated sidecar stream; a missing "collecting
stopped" event; an event with no variant set; frames with no usable gaze; sidecar
timestamps that precede the origin; gaze positions outside the frame.

## 11. Command line

One executable, one interface. There is no separate machine-readable frontend: the
summary of §9 is plain text, and anything needing structured output should get a flag
rather than a second binary.

    glasses-gaze-overlay [options] <recording-directory>...

| Option | Effect |
| --- | --- |
| `-o`, `--output PATH` | Write to `PATH` instead of the default name (§8). Single recording only. |
| `--start SECONDS` | Clip start, seconds from the beginning of the recording (§8.1). Single recording only. |
| `--stop SECONDS` | Clip stop (§8.1). Single recording only. |
| `--radius PIXELS` | Marker outer radius. Default 60. |
| `--thickness PIXELS` | Marker ring thickness. Default 10. |
| `--color COLOR` | Marker color, `#rrggbb` or a basic color name. Default red. |
| `--opacity FRACTION` | Marker opacity, 0 to 1. Default 1. |
| `--bitrate RATE` | Encoder rate, as a number or suffixed `k` or `M`. Default targets the source (§8). |
| `--match-size` | Aim at the source's own rate, for an output of about its size (§8). Refused with `--bitrate`. |
| `--keyframe-interval N` | Largest gap between key frames, in frames. Default follows the source (§8). |
| `--encoder NAME` | Force an encoder backend instead of the platform default. |
| `--jobs N` | Concurrent recordings. Default: a sensible fraction of available cores. |
| `--force` | Overwrite an existing output file. |
| `--quiet` | Errors and the final summary only. |
| `--verbose` | Per-recording progress. Repeatable for more detail. |
| `--version` | Version, and the decoder and encoder backends available. |
| `--help` | Usage. |

Options restricted to a single recording are rejected with a message saying so when
several are given, rather than silently applying to all or to the first.

`--version` reports the available decoder and encoder backends because which one ran is
the first question asked when output differs between machines.

## 12. Out of scope

Live or streaming input. Reading input over a network. Interpolated gaze. Trimming
several recordings in one invocation, or trimming by anything other than time.

**Rotated video.** Recordings are not rotated. If a rotated recording ever appears, the
tool must fail rather than guess, because a marker composited without accounting for
rotation lands in the wrong place while looking entirely plausible. Rendering
anything other than the marker described here. Any output format other than a video
file alongside its input.
