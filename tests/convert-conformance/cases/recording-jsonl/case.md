# recording-jsonl

A recording with three data files of the nine, a recording.json and other files.
Pins SPEC 2 (absent data files are not an error, other files are ignored, recording.json
is copied unchanged and not read: it is not even JSON here), 4 (records in file order,
not sorted by time), 5 (one output file per data file present) and 5.1 (a Gaze2D with
nothing set still writes its timestamp and `valid`; an unset message field is not
written, and in CSV leaves its columns empty).
