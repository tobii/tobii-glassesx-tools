# Specification: recording data converter

This document defines the required behavior of `glasses-data-convert`. It is written in
terms of inputs and outputs only. Where it is ambiguous or incomplete, raise an issue
against it.

The converter writes the data files of a Glasses X recording as JSON Lines or CSV, so
that tools that cannot read protobuf can use them.

## 1. Scope

The tool reads complete recording directories and, for each one, writes a folder holding
one text file per data file in the recording. Every record and every field the
recording's own schema declares is written; nothing is selected, resampled, aligned or
derived.

It is a batch, non-interactive command-line tool. It does not read the video.

## 2. Input

The only accepted input is a **recording directory**: the folder the Glasses X
application saves for one recording.

It must contain `glassesdata.proto`, the protobuf schema of its data files, and at least
one of the data files in this table:

| File | Message |
| --- | --- |
| `gaze2d.pb.gz` | `Gaze2D` |
| `gaze3d.pb.gz` | `Gaze3D` |
| `accelerometergyro.pb.gz` | `AccelerometerGyro` |
| `magnetometer.pb.gz` | `Magnetometer` |
| `scenecameradata.pb.gz` | `SceneCameraData` |
| `glassesevents.pb.gz` | `GlassesEvent` |
| `userevents.pb.gz` | `UserEvent` |
| `utcmapping.pb.gz` | `UtcTimeMapping` |
| `geographiccoordinates.pb.gz` | `GeographicalCoordinates` |

Any data file may be absent, and any may hold no records. A file holds a sequence of
records of the message named beside it; a protobuf record does not say which message it
is, so this table is what tells the tool.

- `recording.json`, when present, is copied to the output unchanged (§5). It is not read.
- A file ending in `.pb.gz` that is not in the table is not converted, and is reported as
  a warning naming it: the tool cannot know its message.
- Any other file is ignored.

### 2.1 Data files

Each data file is gzip-compressed. The decompressed bytes are a sequence of records,
each a protobuf varint giving the record's length in bytes, followed by exactly that
many bytes of message payload.

A record whose declared length exceeds the bytes remaining is a truncated file: the
records before it are written and the truncation is reported as a warning, not an
error. Recordings do end abruptly.

## 3. Schema

The bundled `glassesdata.proto` is the schema for that recording, and the only schema
used to read it. The rules of the overlay's specification (`SPEC.md` §3) apply
unchanged:

- It is parsed from the recording directory at run time.
- The tool contains no built-in, embedded or fallback schema. A missing or unparseable
  schema fails the recording.
- Messages are found by their unqualified name. A data file whose message the schema
  does not declare fails the recording, naming the file and the message.

Field numbers, field names and field types are never compiled in. The output's fields
come from the schema, so a field that a newer recording adds is written without any
change to the tool.

## 4. Records

Each record is decoded as its file's message. Records are written in file order; the
tool does not sort them.

- A record that cannot be decoded as its message fails the recording, naming the file
  and the record's position, counted from 1.
- A record may hold a field number the schema does not declare. Such a field cannot be
  named, so it is not written. Each file where this happens is reported as a warning
  with the number of records affected.

## 5. Output

For a recording directory `R`, the output is a folder named `R-data`, written **beside
the recording directory, not inside it**. With `--output DIR`, it is written inside
`DIR` instead, which is created if it does not exist. The same `DIR` serves several
recordings, since each folder carries its recording's name.

The folder holds, for each data file present:

    <name>.jsonl    with --format jsonl (the default)
    <name>.csv      with --format csv

where `<name>` is the data file's name without `.pb.gz`, and a copy of `recording.json`
when the recording has one. A data file with no records gives a file with no records:
an empty `.jsonl`, or a `.csv` holding only its header.

- The folder is written **atomically**: into a temporary folder in the destination, then
  renamed into place once complete. A failed or interrupted run never leaves a partial
  folder at the final path.
- An existing output folder is not replaced unless `--force` is given. That is checked
  before the recording is read.
- Files are UTF-8, and lines end with a single line feed.

### 5.1 Which fields are written

Protobuf tells some fields apart from their default value and not others:

| Field | Written when |
| --- | --- |
| a singular scalar or enum field without `optional` | always, with its value, which may be the type's default |
| a field declared `optional` | it is set |
| a message field | it is set |
| a member of a `oneof` | it is the member that is set |
| a repeated or map field | always; empty when it has no elements |

A `false` validity field is therefore always written, and an optional field that was
never set is never written as though it had been. This matches the proto3 JSON mapping
with fields without presence always printed.

### 5.2 JSON Lines

One JSON object per record, one record per line, with nothing else on the line.

- Field names are the names in the schema, such as `timestamp_us`, not converted to
  camel case.
- Field order is the order the schema declares them.
- 64-bit integers (`int64`, `uint64`, `sint64`, `fixed64`, `sfixed64`) are written as
  **JSON strings**, such as `"timestamp_us":"1234567"`. A JSON number is read as a
  double by most readers, MATLAB's `jsondecode` among them, and a double holds integers
  exactly only up to 2^53; a string keeps every digit, and the reader converts it.
  Other integers are JSON numbers.
- `float` and `double` values are JSON numbers, written with the fewest digits that read
  back as the same value: a `float` holding 0.1 is `0.1`. Not-a-number and the infinities, which JSON numbers cannot
  express, are the strings `"NaN"`, `"Infinity"` and `"-Infinity"`.
- Booleans are `true` and `false`.
- Enum values are written by name; a number the schema does not name is written as the
  number.
- Strings are JSON strings. Bytes are base64 strings.
- A message field is a nested object, and a repeated field is an array.

This is the proto3 JSON mapping, with the field names kept as declared.

### 5.3 CSV

One header line naming the columns, then one line per record.

- The columns come from the schema, not from the records, so every file of one message
  has the same columns whatever its records hold. They are in the order the schema
  declares the fields, a message field's own columns standing in its place.
- A message field contributes its fields as columns, named with a dot: `gaze.x`,
  `left.gaze_origin_mm.x`. A message field with no fields contributes no column.
- A `oneof` contributes one column named after it, holding the name of the member that
  is set, or empty when none is. The column comes just before its first member's, with
  the same dotted prefix. Its members contribute their own columns as well.
- A field that is not written by §5.1 leaves its columns empty.
- Integers, 64-bit ones included, are written in decimal. A reader that converts them to
  double loses digits above 2^53, as with JSON numbers; recording timestamps are well
  below that.
- `float` and `double` values are written as in JSON Lines, except that not-a-number and
  the infinities are `NaN`, `Inf` and `-Inf`.
- Booleans are `true` and `false`. Enum values are written by name, or as the number
  when the schema does not name it. Bytes are base64.
- A value holding a comma, a double quote, a carriage return or a line feed is enclosed
  in double quotes, with each double quote inside it doubled (RFC 4180).

A CSV line has a fixed set of columns and a repeated field does not. A message that has
a repeated or map field anywhere within it, or that contains itself, has no CSV form:
converting its file to CSV fails the recording, naming the field, rather than choosing
an element or inventing columns. JSON Lines writes these as arrays.

## 6. Batch behavior

The overlay's batch rules (`SPEC.md` §9) apply: wildcards in the last part of a
directory argument are expanded, trailing separators are not part of the name, each
recording is converted independently, a summary names every failure and its reason,
and the exit status is non-zero if any recording failed. Recordings are converted one
at a time.

Warnings (§2, §2.1, §4) are written to standard error as they occur, each naming the
recording and the file, and are not failures.

## 7. Failure conditions

Fail the affected recording, with a message naming the cause:

- the directory does not exist or is not a directory;
- `glassesdata.proto` is absent or cannot be parsed;
- none of the data files of §2 is present;
- the schema does not declare a present data file's message (§3);
- a data file is not valid gzip, or cannot be read;
- a record cannot be decoded (§4);
- a message has no CSV form and CSV was asked for (§5.3);
- the output folder exists and `--force` was not given;
- the output cannot be written.

Explicitly **not** failures: an absent data file; a data file with no records; a
truncated data file; a `.pb.gz` file not in §2; fields the schema does not declare.

## 8. Command line

    glasses-data-convert [options] <recording-directory>...

| Option | Effect |
| --- | --- |
| `--format FORMAT` | `jsonl` (default) or `csv`. |
| `-o`, `--output DIR` | Write each recording's folder inside `DIR` instead of beside the recording (§5). |
| `--force` | Replace an existing output folder. |
| `--quiet` | Warnings and errors only: no summary when every recording converted. |
| `--verbose` | Report each recording as it finishes. |
| `--version` | Version. |
| `-h`, `--help` | Usage. |

## 9. Conformance

`tests/convert-conformance/cases/` holds a recording for each rule here that can be
shown with one, and the output this specification requires from it. Where this document
and a case disagree, one of them is wrong, and the fix changes both in one commit.

## 10. Out of scope

Selecting, filtering, resampling or aligning data. Timestamps relative to the video, or
converted to UTC. Reading or converting the video. Reading `recording.json`. Any
format other than JSON Lines and CSV.
