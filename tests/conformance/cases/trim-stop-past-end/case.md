# trim-stop-past-end

Pins SPEC 8.1's clamping. The recording lasts a third of a second and the stop is
5 s, so the stop is clamped to the end and the snippet is the whole recording:
ten frames.

A stop past the end is not an error and does not pad the output. Refusing it, or
writing frames that do not exist, fails here.
