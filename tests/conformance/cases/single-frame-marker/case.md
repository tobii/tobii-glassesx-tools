# single-frame-marker

Pins SPEC 7.3 against the defect it exists to prevent. One sample sits on frame
1 and nothing else is within the window, so frame 1 carries a marker and the nine
others carry none.

A decoder keeps the pictures it hands out as references for the frames that
follow. Compositing into one of those edits a reference, and every frame
predicted from it inherits the marker. The scene never changes, so frames 2 to 9
are predicted straight from frame 1 and would each show the whole marker.

Remove the copy that source.cpp takes before compositing and this case fails on
eight frames at once.
