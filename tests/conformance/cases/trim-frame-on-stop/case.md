# trim-frame-on-stop

Pins the half-open interval of SPEC 8.1. The stop is 0.2 s and frame 6 lies
exactly there, so frame 6 is excluded and the snippet holds frames 0 to 5.

This is exact rather than near: the container's timebase is 1/15360, and frame
6 sits at 3072 ticks, which is 0.2 s to the tick. An interval closed at the top
keeps frame 6 and fails here on the frame count.
