# trim-start-between-frames

Pins SPEC 8.1's frame accuracy. The start is 0.05 s, which is no frame at all: it
falls between frame 1 at 0.033 s and frame 2 at 0.067 s. The first frame at or
after it is frame 2, so the snippet holds eight frames.

The start is not rounded back to a frame, and not rounded back to a key frame
either. Rounding back to frame 1 gives nine frames; rounding back to the key
frame at the start of the recording gives ten.
