# trim-clock-not-rebased

Pins the warning in SPEC 8.1: trimming changes which frames are written and what
timestamps they carry, and changes nothing about which gaze sample belongs to a
frame. Frames are matched on their time in the original recording.

Gaze alternates between x=0.2 and x=0.8 from one frame to the next, and the
snippet starts at 0.1 s, which is three frames in. Matching on the snippet's own
timeline would look each frame up three frames early, and because three is odd
every marker would come back on the far side of the frame: 32 pixels where 128 is
required, and back again.
