# every-type-jsonl

One field of every scalar type, at its default, at its extremes, and an enum number the
schema does not name. Pins SPEC 5.2 / 5.3: 64-bit integers as JSON strings (2^53 + 1
must survive) and as decimal in CSV, float32 and double each with their own fewest
digits (0.1 as a float is `0.1`, not 0.10000000149011612), bytes as base64, enums by
name or else by number, and 5.1: every field without presence written at its default.
