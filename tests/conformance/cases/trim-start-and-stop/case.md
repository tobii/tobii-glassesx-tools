# trim-start-and-stop

Pins SPEC 8.1 with both bounds. From 0.1 s to 0.2 s, which is frame 3 up to but
not including frame 6, so the snippet holds frames 3, 4 and 5.

Both bounds apply at once and independently. A reader that took the stop as a
length rather than a position would keep frames 3 to 8 instead.
