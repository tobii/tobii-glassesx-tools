# trim-start-only

Pins SPEC 8.1 with a start and no stop. The start is 0.1 s, which is exactly
frame 3, so the snippet runs from frame 3 to the end of the recording and holds
seven frames. An omitted stop means the end of the recording, not nothing.

The snippet is zero-based: its first frame is at 0 and the intervals after it are
the recording's own.
