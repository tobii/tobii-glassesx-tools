#!/usr/bin/env python3
"""Build the converter's conformance cases under tests/convert-conformance/cases.

A case is a recording plus what docs/SPEC-glasses-data-convert.md requires the program to
do with it: the exit status, the messages, and every output file byte for byte. The
recording is written here field by field; the expected output is worked out here from the
specification's rules, which are written out again in this file, and never taken from
running the program. A corpus whose expectations came from the program under test only
says the program agrees with itself.

Run from anywhere:  tools/make_convert_cases.py
"""

import base64
from decimal import Decimal
import gzip
import json
import math
import shutil
import struct
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CASES = ROOT / "tests" / "convert-conformance" / "cases"

# --- the wire format ------------------------------------------------------------------

def varint(value: int) -> bytes:
    value &= (1 << 64) - 1  # negative int32 and int64 travel as ten-byte two's complement
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def tag(number: int, wire: int) -> bytes:
    return varint((number << 3) | wire)


def zigzag(value: int, bits: int) -> int:
    return (value << 1) ^ (value >> (bits - 1))


def delimited(records: list[bytes]) -> bytes:
    return b"".join(varint(len(r)) + r for r in records)


def gzipped(data: bytes) -> bytes:
    # mtime fixed so a regenerated case is byte-identical when nothing changed.
    return gzip.compress(data, mtime=0)

# --- a schema, small enough to write out by hand -----------------------------------------

INT32_LIKE = {"int32", "uint32", "sint32", "fixed32", "sfixed32"}
INT64_LIKE = {"int64", "uint64", "sint64", "fixed64", "sfixed64"}
SCALARS = INT32_LIKE | INT64_LIKE | {"float", "double", "bool", "string", "bytes"}


@dataclass
class Field:
    name: str
    number: int
    type: str              # a scalar type, "enum", "message" or "map"
    label: str = ""        # "", "optional" or "repeated"
    of: str = ""           # the enum or message type; for a map, "key,value"
    oneof: str = ""


class Schema:
    def __init__(self, messages: dict[str, list[Field]], enums: dict[str, list[tuple[str, int]]] | None = None):
        self.messages = messages
        self.enums = enums or {}

    def text(self) -> str:
        lines = ['syntax = "proto3";', "package com.tobii.glasses.data;", ""]
        for name, values in self.enums.items():
            lines.append(f"enum {name} {{ " + " ".join(f"{v} = {n};" for v, n in values) + " }")
        for name, fields in self.messages.items():
            lines.append(f"message {name} {{")
            open_oneof = ""
            for f in fields:
                if f.oneof != open_oneof:
                    if open_oneof:
                        lines.append("  }")
                    if f.oneof:
                        lines.append(f"  oneof {f.oneof} {{")
                    open_oneof = f.oneof
                indent = "    " if f.oneof else "  "
                if f.type == "map":
                    key, value = f.of.split(",")
                    declared = f"map<{key}, {value}>"
                else:
                    declared = f.of if f.type in ("enum", "message") else f.type
                label = f"{f.label} " if f.label else ""
                lines.append(f"{indent}{label}{declared} {f.name} = {f.number};")
            if open_oneof:
                lines.append("  }")
            lines.append("}")
        return "\n".join(lines) + "\n"

    def fields(self, message: str) -> list[Field]:
        return self.messages[message]

    # -- encoding a record -------------------------------------------------------------

    def encode(self, message: str, values: dict) -> bytes:
        out = b""
        for f in self.fields(message):
            if f.name not in values:
                continue
            value = values[f.name]
            if f.type == "map":
                key_type, value_type = f.of.split(",")
                for key, item in value.items():
                    entry = self.one(1, key_type, "", key) + self.one(2, value_type, "", item)
                    out += tag(f.number, 2) + varint(len(entry)) + entry
            elif f.label == "repeated":
                if f.type in SCALARS - {"string", "bytes"} or f.type == "enum":
                    # proto3 packs repeated numbers by default
                    payload = b"".join(self.raw(f.type, item) for item in value)
                    if payload:
                        out += tag(f.number, 2) + varint(len(payload)) + payload
                else:
                    for item in value:
                        out += self.one(f.number, f.type, f.of, item)
            else:
                out += self.one(f.number, f.type, f.of, value)
        return out

    def one(self, number: int, type_: str, of: str, value) -> bytes:
        if type_ == "message":
            payload = self.encode(of, value)
            return tag(number, 2) + varint(len(payload)) + payload
        if type_ in ("string", "bytes"):
            payload = value.encode() if type_ == "string" else value
            return tag(number, 2) + varint(len(payload)) + payload
        wire = {"fixed32": 5, "sfixed32": 5, "float": 5, "fixed64": 1, "sfixed64": 1, "double": 1}.get(type_, 0)
        return tag(number, wire) + self.raw(type_, value)

    @staticmethod
    def raw(type_: str, value) -> bytes:
        if type_ in ("int32", "int64", "uint32", "uint64", "enum"):
            return varint(value)
        if type_ == "bool":
            return varint(1 if value else 0)
        if type_ == "sint32":
            return varint(zigzag(value, 32))
        if type_ == "sint64":
            return varint(zigzag(value, 64))
        packing = {"fixed32": "<I", "sfixed32": "<i", "float": "<f",
                   "fixed64": "<Q", "sfixed64": "<q", "double": "<d"}[type_]
        return struct.pack(packing, value)

# --- what the specification requires, worked out again ---------------------------------

def written(f: Field, values: dict) -> bool:
    """SPEC 5.1: which fields are written."""
    if f.label == "repeated" or f.type == "map":
        return True
    if f.label == "optional" or f.type == "message" or f.oneof:
        return f.name in values
    return True


def default(f: Field):
    if f.label == "repeated":
        return []
    if f.type == "map":
        return {}
    return {"string": "", "bytes": b"", "bool": False, "float": 0.0, "double": 0.0}.get(f.type, 0)


def shortest(value: float, bits: int) -> str:
    """SPEC 5.2: the fewest digits that read back as the same value."""
    def same(a: float, b: float) -> bool:
        if bits == 32:
            return struct.pack("<f", a) == struct.pack("<f", b)
        return a == b

    if bits == 32:
        value = struct.unpack("<f", struct.pack("<f", value))[0]
    for digits in range(1, 18):
        mantissa = f"{value:.{digits - 1}e}"
        if same(float(mantissa), value):
            break
    plain = format(Decimal(mantissa), "f")
    # The specification asks for the fewest digits and leaves the notation to the writer.
    # Every value in these cases is chosen so that plain notation is also the shorter
    # one, so that nothing here depends on that choice.
    assert len(plain) < len(mantissa), f"{value} is shorter with an exponent; pick another value"
    return plain


def floating(value: float, bits: int, *, csv: bool) -> str:
    if math.isnan(value):
        return "NaN"
    if math.isinf(value):
        if csv:
            return "Inf" if value > 0 else "-Inf"
        return "Infinity" if value > 0 else "-Infinity"
    return shortest(value, bits)


class Expect:
    """The output SPEC 5 requires for one message."""

    def __init__(self, schema: Schema):
        self.schema = schema

    # -- JSON Lines, SPEC 5.2 -----------------------------------------------------------

    def json_value(self, type_: str, of: str, value) -> str:
        if type_ in INT32_LIKE:
            return str(value)
        if type_ in INT64_LIKE:
            return f'"{value}"'  # as a string, so no digit is lost
        if type_ in ("float", "double"):
            text = floating(value, 32 if type_ == "float" else 64, csv=False)
            return f'"{text}"' if text in ("NaN", "Infinity", "-Infinity") else text
        if type_ == "bool":
            return "true" if value else "false"
        if type_ == "enum":
            names = {n: v for v, n in self.schema.enums[of]}
            return json.dumps(names[value]) if value in names else str(value)
        if type_ == "string":
            return json.dumps(value, ensure_ascii=False)
        if type_ == "bytes":
            return json.dumps(base64.b64encode(value).decode())
        if type_ == "message":
            return self.json_message(of, value)
        raise AssertionError(type_)

    def json_message(self, message: str, values: dict) -> str:
        parts = []
        for f in self.schema.fields(message):
            if not written(f, values):
                continue
            value = values.get(f.name, default(f))
            if f.type == "map":
                key_type, value_type = f.of.split(",")
                items = []
                for key, item in value.items():
                    key_text = self.json_value(key_type, "", key)
                    if not key_text.startswith('"'):
                        key_text = f'"{key_text}"'  # a JSON object's keys are strings
                    items.append(key_text + ":" + self.json_value(value_type, "", item))
                text = "{" + ",".join(items) + "}"
            elif f.label == "repeated":
                text = "[" + ",".join(self.json_value(f.type, f.of, item) for item in value) + "]"
            else:
                text = self.json_value(f.type, f.of, value)
            parts.append(json.dumps(f.name) + ":" + text)
        return "{" + ",".join(parts) + "}"

    def jsonl(self, message: str, records: list[dict]) -> bytes:
        return "".join(self.json_message(message, r) + "\n" for r in records).encode()

    # -- CSV, SPEC 5.3 ------------------------------------------------------------------

    def csv_value(self, f: Field, value) -> str:
        if f.type in INT32_LIKE | INT64_LIKE:
            return str(value)
        if f.type in ("float", "double"):
            return floating(value, 32 if f.type == "float" else 64, csv=True)
        if f.type == "bool":
            return "true" if value else "false"
        if f.type == "enum":
            names = {n: v for v, n in self.schema.enums[f.of]}
            return names.get(value, str(value))
        if f.type == "bytes":
            return base64.b64encode(value).decode()
        return value

    def csv_walk(self, message: str, values: dict | None, prefix: str, within: tuple) -> tuple[list, list]:
        """Columns and cells together. `values` is None where the enclosing message is
        not written, which leaves every column under it empty."""
        if message in within:
            raise NoCsv(message)
        within = within + (message,)
        header, cells, placed = [], [], set()
        for f in self.schema.fields(message):
            if f.label == "repeated" or f.type == "map":
                raise NoCsv(f"{message}.{f.name}")
            if f.oneof and f.oneof not in placed:
                # one column for the oneof, just before its first member's
                placed.add(f.oneof)
                header.append(prefix + f.oneof)
                chosen = "" if values is None else next(
                    (g.name for g in self.schema.fields(message) if g.oneof == f.oneof and g.name in values), "")
                cells.append(chosen)
            if f.type == "message":
                inner = values[f.name] if values is not None and f.name in values else None
                h, c = self.csv_walk(f.of, inner, prefix + f.name + ".", within)
                header += h
                cells += c
            else:
                header.append(prefix + f.name)
                if values is None or not written(f, values):
                    cells.append("")
                else:
                    cells.append(self.csv_value(f, values.get(f.name, default(f))))
        return header, cells

    def csv(self, message: str, records: list[dict]) -> bytes:
        header, _ = self.csv_walk(message, None, "", ())
        lines = [",".join(cell(h) for h in header)]
        for r in records:
            _, cells = self.csv_walk(message, r, "", ())
            lines.append(",".join(cell(c) for c in cells))
        return "".join(line + "\n" for line in lines).encode()


class NoCsv(Exception):
    pass


def cell(value: str) -> str:
    """RFC 4180: quoted only when it has to be."""
    if any(c in value for c in ',"\r\n'):
        return '"' + value.replace('"', '""') + '"'
    return value

# --- writing a case -------------------------------------------------------------------

STEMS = {
    "Gaze2D": "gaze2d", "Gaze3D": "gaze3d", "AccelerometerGyro": "accelerometergyro",
    "Magnetometer": "magnetometer", "SceneCameraData": "scenecameradata",
    "GlassesEvent": "glassesevents", "UserEvent": "userevents", "UtcTimeMapping": "utcmapping",
    "GeographicalCoordinates": "geographiccoordinates",
}


@dataclass
class Data:
    """One data file: its message and records. A record is a dict of field values, or
    raw bytes to put in the file as they are; `cut` drops that many bytes off the end."""
    message: str
    records: list
    cut: int = 0
    raw: bytes | None = None  # the whole file as is, when it is not to be gzip at all


def write_case(name: str, *, pins: str, schema: Schema | None, data: list[Data], csv: bool = False,
               extra: dict[str, bytes] | None = None, args: list[str] | None = None,
               fails: list[str] | None = None, warnings: list[list[str]] | None = None,
               existing: dict[str, bytes] | None = None, schema_text: str | None = None,
               output_expected: bool = True):
    case = CASES / name
    recording = case / "recording"
    expected = case / "expected"
    recording.mkdir(parents=True)
    expected.mkdir()

    if schema_text is not None:
        (recording / "glassesdata.proto").write_text(schema_text)
    elif schema is not None:
        (recording / "glassesdata.proto").write_text(schema.text())

    outputs: dict[str, bytes] = {}
    expect = Expect(schema) if schema is not None else None

    for one in data:
        stem = STEMS[one.message]
        if one.raw is not None:
            (recording / f"{stem}.pb.gz").write_bytes(one.raw)
            continue
        payloads = [r if isinstance(r, bytes) else schema.encode(one.message, r) for r in one.records]
        stream = delimited(payloads)
        if one.cut:
            stream = stream[:-one.cut]
        (recording / f"{stem}.pb.gz").write_bytes(gzipped(stream))

        # What reaches the output: the records before a cut, and none of the undeclared
        # fields, which are simply not part of the dict a record was written from.
        kept = [r for r in one.records if isinstance(r, dict)]
        if one.cut:
            kept = kept[:-1]
        if expect is not None and output_expected:
            try:
                outputs[f"{stem}.csv" if csv else f"{stem}.jsonl"] = (
                    expect.csv(one.message, kept) if csv else expect.jsonl(one.message, kept))
            except NoCsv:
                assert fails, f"{name}: no CSV form, but the case does not expect a failure"

    for file, content in (extra or {}).items():
        (recording / file).write_bytes(content)
        if file == "recording.json":
            outputs[file] = content  # copied unchanged, never read

    if args:
        (case / "args").write_text("\n".join(args) + "\n")
    if csv:
        with (case / "args").open("a") as f:
            f.write("--format\ncsv\n")

    if existing is not None:
        (case / "existing").mkdir()
        for file, content in existing.items():
            (case / "existing" / file).write_bytes(content)

    (expected / "status").write_text("1\n" if fails else "0\n")

    # A message is a line of fragments, tab-separated, that one line of standard error
    # must hold. The specification names what a message must say, not its wording.
    lines = [["warning", *w] for w in (warnings or [])]
    if fails:
        lines.append(fails)
    if lines:
        (expected / "messages").write_text("".join("\t".join(f) + "\n" for f in lines))

    if fails or not output_expected:
        pass  # no output folder may exist afterwards
    else:
        (expected / "output").mkdir()
        for file, content in outputs.items():
            (expected / "output" / file).write_bytes(content)

    (case / "case.md").write_text(f"# {name}\n\n{pins.strip()}\n")

# --- the schemas ----------------------------------------------------------------------

POINT = [Field("x", 1, "float"), Field("y", 2, "float")]

GAZE2D = Schema({
    "Point2D": POINT,
    "Gaze2D": [Field("timestamp_us", 1, "int64"), Field("gaze", 2, "message", of="Point2D"),
               Field("valid", 3, "bool")],
})

EVERY_TYPE = Schema(
    {
        "UserEvent": [
            Field("timestamp_us", 1, "int64"),
            Field("i32", 2, "int32"), Field("i64", 3, "int64"),
            Field("u32", 4, "uint32"), Field("u64", 5, "uint64"),
            Field("s32", 6, "sint32"), Field("s64", 7, "sint64"),
            Field("f32", 8, "fixed32"), Field("f64", 9, "fixed64"),
            Field("sf32", 10, "sfixed32"), Field("sf64", 11, "sfixed64"),
            Field("single", 12, "float"), Field("twice", 13, "double"),
            Field("flag", 14, "bool"), Field("text", 15, "string"), Field("blob", 16, "bytes"),
            Field("kind", 17, "enum", of="Kind"),
        ],
    },
    {"Kind": [("KIND_UNSPECIFIED", 0), ("KIND_MARK", 1), ("KIND_NOTE", 2)]},
)

EVERY_TYPE_RECORDS = [
    {   # every field at its type's default, none of them on the wire
    },
    {
        "timestamp_us": 9_007_199_254_740_993,  # 2^53 + 1: a double would read ...992
        "i32": -2_147_483_648, "i64": -9_223_372_036_854_775_808,
        "u32": 4_294_967_295, "u64": 18_446_744_073_709_551_615,
        "s32": -1, "s64": -9_007_199_254_740_993,
        "f32": 4_294_967_295, "f64": 18_446_744_073_709_551_615,
        "sf32": -7, "sf64": 9_223_372_036_854_775_807,
        "single": 0.1, "twice": 0.1,
        "flag": True, "text": "plain", "blob": bytes([0, 1, 2, 250, 251, 252, 253, 254, 255]),
        "kind": 2,
    },
    {
        "timestamp_us": 1, "single": 1.0, "twice": 0.025775000000000003,
        "text": "", "blob": b"ab", "kind": 7,  # a number the enum does not name
    },
]

OPTIONAL = Schema({
    "Magnetometer": [
        Field("timestamp_us", 1, "int64"),
        Field("x", 2, "float", label="optional"),
        Field("count", 3, "int32", label="optional"),
        Field("note", 4, "string", label="optional"),
        Field("plain", 5, "int32"),
    ],
})

OPTIONAL_RECORDS = [
    {"timestamp_us": 10},                                                 # nothing set
    {"timestamp_us": 20, "x": 0.0, "count": 0, "note": "", "plain": 0},   # set, to the default
    {"timestamp_us": 30, "x": 2.5, "count": -3, "note": "n", "plain": 4},
]

EVENTS = Schema({
    "Point2D": POINT,
    "GlassesEvent": [
        Field("timestamp_us", 1, "int64"),
        Field("started", 2, "message", of="Started", oneof="event"),
        Field("dropped", 3, "message", of="Dropped", oneof="event"),
        Field("note", 4, "string", oneof="event"),
        Field("where", 5, "message", of="Point2D"),
    ],
    "Started": [],
    "Dropped": [Field("count", 1, "int32"), Field("info", 2, "string")],
})

EVENT_RECORDS = [
    {"timestamp_us": 1, "started": {}},
    {"timestamp_us": 2, "dropped": {"count": 3, "info": "late"}},
    {"timestamp_us": 3, "dropped": {}},
    {"timestamp_us": 4, "note": ""},
    {"timestamp_us": 5, "where": {"x": 0.5}},
    {"timestamp_us": 6},
]

SPECIAL = Schema({
    "AccelerometerGyro": [
        Field("timestamp_us", 1, "int64"),
        Field("single", 2, "float"),
        Field("twice", 3, "double"),
    ],
})

SPECIAL_RECORDS = [
    {"timestamp_us": 1, "single": math.nan, "twice": math.nan},
    {"timestamp_us": 2, "single": math.inf, "twice": math.inf},
    {"timestamp_us": 3, "single": -math.inf, "twice": -math.inf},
    {"timestamp_us": 4, "single": 0.1, "twice": 0.1},
    {"timestamp_us": 5, "single": 1024.0, "twice": 1024.0},
    {"timestamp_us": 6, "single": -0.00123, "twice": 123456.789},
    {"timestamp_us": 7, "single": 65504.0, "twice": 1 / 3},
]

TEXT = Schema({"UserEvent": [Field("timestamp_us", 1, "int64"), Field("text", 2, "string")]})

TEXT_RECORDS = [
    {"timestamp_us": 1, "text": "plain"},
    {"timestamp_us": 2, "text": "a,b"},
    {"timestamp_us": 3, "text": 'say "hi"'},
    {"timestamp_us": 4, "text": "two\nlines"},
    {"timestamp_us": 5, "text": "carriage\rreturn"},
    {"timestamp_us": 6, "text": "tab\there and \\ back"},
    {"timestamp_us": 7, "text": "bell\x07"},
    {"timestamp_us": 8, "text": "Göteborg – 視線"},
    {"timestamp_us": 9, "text": " spaced "},
]

REPEATED = Schema({
    "Point2D": POINT,
    "Gaze3D": [
        Field("timestamp_us", 1, "int64"),
        Field("numbers", 2, "int32", label="repeated"),
        Field("big", 3, "int64", label="repeated"),
        Field("words", 4, "string", label="repeated"),
        Field("points", 5, "message", label="repeated", of="Point2D"),
        Field("tally", 6, "map", of="string,int32"),
    ],
})

REPEATED_RECORDS = [
    {"timestamp_us": 1},
    {"timestamp_us": 2, "numbers": [1, -2, 3], "big": [9_007_199_254_740_993], "words": ["a", "b,c"],
     "points": [{"x": 1.5, "y": 2.0}, {}], "tally": {"blinks": 4}},
]

NESTED_REPEATED = Schema({
    "Eye": [Field("pupil", 1, "float"), Field("glints", 2, "float", label="repeated")],
    "Gaze3D": [Field("timestamp_us", 1, "int64"), Field("left", 2, "message", of="Eye")],
})

RECURSIVE = Schema({
    "Node": [Field("value", 1, "int32"), Field("next", 2, "message", of="Node")],
    "SceneCameraData": [Field("timestamp_us", 1, "int64"), Field("chain", 2, "message", of="Node")],
})

RECURSIVE_RECORDS = [
    {"timestamp_us": 1, "chain": {"value": 1, "next": {"value": 2}}},
]

# Several messages in one schema, for the cases about the recording as a whole.
WHOLE = Schema({
    "Point2D": POINT,
    "Gaze2D": GAZE2D.messages["Gaze2D"],
    "Magnetometer": [Field("timestamp_us", 1, "int64"), Field("x", 2, "float"), Field("y", 3, "float"),
                     Field("z", 4, "float")],
    "UtcTimeMapping": [Field("timestamp_us", 1, "int64"), Field("utc_us", 2, "int64")],
})

GAZE_RECORDS = [
    {"timestamp_us": 1000, "gaze": {"x": 0.5, "y": 0.25}, "valid": True},
    {"timestamp_us": 1004},                                          # nothing set at all
    {"timestamp_us": 1008, "gaze": {"x": 0.0, "y": 0.0}, "valid": False},
    {"timestamp_us": 996, "gaze": {"x": 1.0, "y": 0.75}, "valid": True},  # earlier, later in the file
]

MAGNETOMETER_RECORDS = [{"timestamp_us": 1000, "x": 12.5, "y": -3.25, "z": 40.0}]
UTC_RECORDS = [{"timestamp_us": 1000, "utc_us": 1_765_500_000_000_000}]

RECORDING_JSON = b'{"name": "not even read", this is deliberately not JSON\n'


def main():
    if CASES.exists():
        shutil.rmtree(CASES)
    CASES.mkdir(parents=True)
    readme = ROOT / "tests" / "convert-conformance" / "README.md"
    assert readme.exists(), "the corpus README is missing"

    whole = [Data("Gaze2D", GAZE_RECORDS), Data("Magnetometer", MAGNETOMETER_RECORDS),
             Data("UtcTimeMapping", UTC_RECORDS)]
    for fmt, csv in (("jsonl", False), ("csv", True)):
        write_case(f"recording-{fmt}", csv=csv, schema=WHOLE, data=whole,
                   extra={"recording.json": RECORDING_JSON, "scenevideo.mp4": b"not a video",
                          "notes.txt": b"ignored\n"},
                   pins="""
A recording with three data files of the nine, a recording.json and other files.
Pins SPEC 2 (absent data files are not an error, other files are ignored, recording.json
is copied unchanged and not read: it is not even JSON here), 4 (records in file order,
not sorted by time), 5 (one output file per data file present) and 5.1 (a Gaze2D with
nothing set still writes its timestamp and `valid`; an unset message field is not
written, and in CSV leaves its columns empty).""")

        write_case(f"every-type-{fmt}", csv=csv, schema=EVERY_TYPE, data=[Data("UserEvent", EVERY_TYPE_RECORDS)],
                   pins="""
One field of every scalar type, at its default, at its extremes, and an enum number the
schema does not name. Pins SPEC 5.2 / 5.3: 64-bit integers as JSON strings (2^53 + 1
must survive) and as decimal in CSV, float32 and double each with their own fewest
digits (0.1 as a float is `0.1`, not 0.10000000149011612), bytes as base64, enums by
name or else by number, and 5.1: every field without presence written at its default.""")

        write_case(f"optional-{fmt}", csv=csv, schema=OPTIONAL, data=[Data("Magnetometer", OPTIONAL_RECORDS)],
                   pins="""
`optional` fields unset, set to their default, and set to something else. Pins SPEC 5.1:
an optional field is written exactly when it is set, so one set to 0 or "" is written
and one never set is not (an empty cell in CSV, an absent key in JSON Lines).""")

        write_case(f"oneof-{fmt}", csv=csv, schema=EVENTS, data=[Data("GlassesEvent", EVENT_RECORDS)],
                   pins="""
A oneof of an empty message, a message with fields and a string, with each member set,
a member set to its defaults, and none set. Pins SPEC 5.1 (only the member that is set
is written), 5.3 (one column for the oneof, just before its first member's, holding the
member's name; a message with no fields contributes no column; an unset message field
leaves its columns empty, but a set one with defaults does not).""")

        write_case(f"special-floats-{fmt}", csv=csv, schema=SPECIAL, data=[Data("AccelerometerGyro", SPECIAL_RECORDS)],
                   pins="""
Not-a-number, both infinities and values whose fewest digits differ between float and
double. Pins SPEC 5.2 (`"NaN"`, `"Infinity"`, `"-Infinity"` as JSON strings) and 5.3
(`NaN`, `Inf`, `-Inf`), and the fewest digits that read back as the same value.""")

        write_case(f"text-{fmt}", csv=csv, schema=TEXT, data=[Data("UserEvent", TEXT_RECORDS)],
                   pins="""
Strings holding a comma, a double quote, a line feed, a carriage return, a tab, a
backslash, a control character and text outside ASCII. Pins SPEC 5.2 (valid JSON
strings, one record per line however many line feeds the text holds), 5.3 (RFC 4180:
quoted only when holding a comma, a quote, a CR or an LF, quotes doubled) and 5 (UTF-8).""")

        write_case(f"empty-file-{fmt}", csv=csv, schema=GAZE2D, data=[Data("Gaze2D", [])],
                   pins="""
A data file that holds no records. Pins SPEC 5: an empty `.jsonl`, or a `.csv` holding
only its header, whose columns come from the schema rather than the records (5.3);
SPEC 7: not a failure.""")

    write_case("repeated-jsonl", schema=REPEATED, data=[Data("Gaze3D", REPEATED_RECORDS)],
               pins="""
Repeated numbers, 64-bit numbers, strings and messages, and a map, empty and not.
Pins SPEC 5.1 (always written, `[]` and `{}` when empty) and 5.2 (arrays; a map as an
object, its keys strings).""")

    write_case("repeated-csv", csv=True, schema=REPEATED, data=[Data("Gaze3D", REPEATED_RECORDS)],
               fails=["Gaze3D.numbers"],
               pins="""
The recording of repeated-jsonl, asked for as CSV. Pins SPEC 5.3: a message with a
repeated field has no CSV form, so the recording fails naming the field, and SPEC 5:
no output folder is left behind.""")

    write_case("nested-repeated-csv", csv=True, schema=NESTED_REPEATED,
               data=[Data("Gaze3D", [{"timestamp_us": 1, "left": {"pupil": 3.5, "glints": [1.0]}}])],
               fails=["Eye.glints"],
               pins="""
A repeated field inside a message field. Pins SPEC 5.3: "anywhere within it" — the
recording fails naming the nested field.""")

    write_case("recursive-jsonl", schema=RECURSIVE, data=[Data("SceneCameraData", RECURSIVE_RECORDS)],
               pins="""
A message that contains itself. Pins SPEC 5.2: written as nested objects as deep as the
record goes.""")

    write_case("recursive-csv", csv=True, schema=RECURSIVE, data=[Data("SceneCameraData", RECURSIVE_RECORDS)],
               fails=["Node"],
               pins="""
The recording of recursive-jsonl, asked for as CSV. Pins SPEC 5.3: a message that
contains itself has no CSV form, and the recording fails naming it.""")

    write_case("truncated", schema=WHOLE,
               data=[Data("Gaze2D", GAZE_RECORDS[:3], cut=3), Data("UtcTimeMapping", UTC_RECORDS)],
               warnings=[["gaze2d.pb.gz"]],
               pins="""
A data file whose last record is cut short. Pins SPEC 2.1: the records before it are
written and the truncation is a warning naming the file, not a failure (SPEC 7).""")

    unknown = WHOLE.encode("Gaze2D", GAZE_RECORDS[0])
    write_case("unknown-data-file", schema=WHOLE, data=[Data("UtcTimeMapping", UTC_RECORDS)],
               extra={"mystery.pb.gz": gzipped(delimited([unknown]))},
               warnings=[["mystery.pb.gz"]],
               pins="""
A `.pb.gz` file that is not in SPEC 2's table. Pins SPEC 2: it is not converted, and a
warning names it; the recording still succeeds (SPEC 7).""")

    undeclared = [GAZE2D.encode("Gaze2D", GAZE_RECORDS[0]) + tag(9, 0) + varint(5),
                  GAZE2D.encode("Gaze2D", GAZE_RECORDS[1]),
                  GAZE2D.encode("Gaze2D", GAZE_RECORDS[2]) + tag(10, 2) + varint(3) + b"abc"]
    case_records = [GAZE_RECORDS[0], GAZE_RECORDS[1], GAZE_RECORDS[2]]
    write_case("undeclared-fields", schema=GAZE2D, data=[Data("Gaze2D", undeclared)], output_expected=False,
               warnings=[["gaze2d.pb.gz", "2 record"]], pins="""
Records holding field numbers the schema does not declare, in two of three records.
Pins SPEC 4: those fields are not written, the rest of each record is, and one warning
names the file and the number of records affected.""")
    # The records went in as bytes, so their expected output is written here: the same
    # records without the undeclared fields.
    out = CASES / "undeclared-fields" / "expected" / "output"
    out.mkdir()
    (out / "gaze2d.jsonl").write_bytes(Expect(GAZE2D).jsonl("Gaze2D", case_records))

    write_case("no-data-files", schema=GAZE2D, data=[], extra={"recording.json": RECORDING_JSON},
               fails=["no data files"], pins="""
A schema and a recording.json but none of the data files. Pins SPEC 7: the recording
fails, and nothing is written.""")

    write_case("schema-missing", schema=None, data=[Data("Gaze2D", [], raw=gzipped(b""))],
               fails=["glassesdata.proto"], pins="""
No glassesdata.proto. Pins SPEC 3: there is no built-in schema to fall back on, so the
recording fails, naming the schema.""")

    write_case("schema-unparseable", schema=None, schema_text="syntax = \"proto3\";\nmessage Gaze2D {\n",
               data=[Data("Gaze2D", [], raw=gzipped(b""))],
               fails=["glassesdata.proto"], pins="""
A glassesdata.proto that is not valid protobuf. Pins SPEC 3: the recording fails,
naming the schema.""")

    write_case("message-not-declared", schema=GAZE2D,
               data=[Data("Gaze2D", GAZE_RECORDS[:1]),
                     Data("Magnetometer", [], raw=gzipped(delimited([b"\x08\x01"])))],
               fails=["magnetometer.pb.gz", "Magnetometer"], pins="""
A data file whose message the schema does not declare. Pins SPEC 3: the recording
fails naming the file and the message, and nothing is written, not even the file that
could be converted (SPEC 5: atomic).""")

    write_case("record-undecodable", schema=WHOLE,
               data=[Data("UtcTimeMapping", UTC_RECORDS),
                     Data("Gaze2D", [GAZE_RECORDS[0], b"\x0f\x01", GAZE_RECORDS[1]])],
               fails=["gaze2d.pb.gz", "record 2"], pins="""
A record that is not valid protobuf (wire type 7 does not exist), second of three.
Pins SPEC 4: the recording fails naming the file and the record, counted from 1;
SPEC 5: no output folder is left, whatever had been written before it.""")

    write_case("not-gzip", schema=GAZE2D, data=[Data("Gaze2D", [], raw=b"plain bytes, not gzip")],
               fails=["gaze2d.pb.gz"], pins="""
A data file that is not gzip. Pins SPEC 7: the recording fails naming the file.""")

    old = {"stale.txt": b"from an earlier run\n"}
    write_case("output-exists", schema=WHOLE, data=[Data("UtcTimeMapping", UTC_RECORDS)],
               existing=old, fails=["exists"], pins="""
The output folder is already there. Pins SPEC 5: without --force the recording fails
and the folder is left exactly as it was.""")

    write_case("output-exists-force", schema=WHOLE, data=[Data("UtcTimeMapping", UTC_RECORDS)],
               existing=old, args=["--force"], pins="""
The output folder is already there, with --force. Pins SPEC 5: it is replaced, so what
was in it before is gone.""")

    print(f"wrote {sum(1 for d in CASES.iterdir() if d.is_dir())} cases to {CASES.relative_to(ROOT)}")


if __name__ == "__main__":
    sys.exit(main())
