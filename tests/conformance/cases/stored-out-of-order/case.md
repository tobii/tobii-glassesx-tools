# stored-out-of-order

Pins SPEC 8 for video stored with B-frames: frames predicted from later ones, so
the file keeps samples in a different order from the one they are shown in. The
glasses do not record that way, but nothing rules it out.

Every frame keeps its own position, in presentation order, and is matched to gaze
at that position. Gaze alternates sides from frame to frame, so a frame matched at
its position in storage order rather than its own lands on the far side.
