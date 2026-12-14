# audio-copied

Pins SPEC 8: the recording carries an AAC track, as the glasses record one, and
the output carries the same frames, byte for byte, at the same positions. As in a
snippet, that is every frame from the first video frame on: the encoder's priming
frame before it is left out.

Every frame has to last for some time, the last one included. A container states
the last one's length only through the track's frame length, which a program that
copies audio without decoding it has to read from the track's configuration;
without it the muxer complains and the last frame lasts no time at all.
