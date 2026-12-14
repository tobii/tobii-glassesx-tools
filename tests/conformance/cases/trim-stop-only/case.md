# trim-stop-only

Pins SPEC 8.1 with a stop and no start. The stop is 0.12 s, which falls between
frame 3 at 0.1 s and frame 4 at 0.133 s, so the snippet holds frames 0 to 3.
An omitted start means the beginning of the recording.

The snippet starts where the recording does, so its origin is zero and its
timestamps are the recording's own.
