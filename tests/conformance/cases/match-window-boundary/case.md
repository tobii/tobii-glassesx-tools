# match-window-boundary

Pins SPEC 6's window. Frame 1's only nearby sample sits exactly 10 000 us away
and must be rejected; frame 2's sits 9 999 us away and must be accepted. Frame 3's
is 10 000 us away on the later side, which is equally too far.

The two differ by a single microsecond, so a window applied inclusively rather
than exclusively marks frame 1 and fails here.
