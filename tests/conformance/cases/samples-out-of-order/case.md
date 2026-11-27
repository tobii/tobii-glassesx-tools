# samples-out-of-order

Pins SPEC 6 against a file whose gaze records are stored newest first. Order in
the file says nothing about order in time, and the markers must land exactly where
they do when the same samples are stored oldest first. A reader that assumes the
file is sorted -- by stopping at the first sample past the frame, or by keeping
the last one seen -- marks the wrong frames here.
