# tobii-glassesx-tools

Command-line tools for recordings made with Tobii Glasses X.

| Tool | What it does |
| --- | --- |
| [`glasses-gaze-overlay`](#glasses-gaze-overlay) | Draws the wearer's gaze point onto a recording's scene video |
| [`glasses-data-convert`](#glasses-data-convert) | Writes a recording's data files as JSON Lines or CSV |

## Download

Download the archive for your computer from the
[releases page](https://github.com/tobii/tobii-glassesx-tools/releases):

| Platform | Requirements |
| --- | --- |
| Windows | 64-bit (x86_64), Windows 10 version 1903 or newer |
| macOS | macOS 14 or newer, Apple Silicon or Intel |
| Linux | x86_64, glibc 2.28 or newer (all current mainstream distributions), and `ffmpeg` installed |

Extract it. You get a folder named `tobii-glassesx-tools` with the programs in it,
along with the license and notices. Nothing else needs installing on Windows or macOS.
On Linux, install `ffmpeg` from your distribution if you don't have it, for example
`sudo apt install ffmpeg`.

The Windows and macOS programs are signed by Tobii AB, and the macOS ones are notarized
by Apple.

## glasses-gaze-overlay

Draws the wearer's gaze point onto the scene video of a Glasses X recording, and saves
the result as a new video you can play in any video player.

### Quick start

Open a terminal in the `tobii-glassesx-tools` folder and give the program a recording
folder:

    glasses-gaze-overlay path/to/20260825T080951Z

This writes `20260825T080951Z-gaze-overlay.mp4` next to the recording folder. The
recording itself is never changed.

### Recordings

Give the program the recording folder as it comes from Glasses X, not a file inside it.
The folder must contain these files, which every Glasses X recording has:

| File | Contents |
| --- | --- |
| `scenevideo.mp4` | the scene video |
| `gaze2d.pb.gz` | the gaze data |
| `glassesevents.pb.gz` | the recording's events |
| `glassesdata.proto` | the description of the two data files |

Other files in the folder are ignored.

### Examples

Several recordings at once:

    glasses-gaze-overlay recordings/*/

Save the result somewhere else, as a folder or as a file name:

    glasses-gaze-overlay --output marked/ recordings/20260825T080951Z
    glasses-gaze-overlay --output session.mp4 recordings/20260825T080951Z

Cut out a clip, from 30 to 45 seconds into the recording:

    glasses-gaze-overlay --start 30 --stop 45 recordings/20260825T080951Z

This writes `20260825T080951Z-gaze-overlay-30-45.mp4`. `--output`, `--start` and
`--stop` work with one recording at a time.

Show progress while it works:

    glasses-gaze-overlay --progress recordings/*/

Run `glasses-gaze-overlay --help` for every option, and `--version` for the version
and the video decoders and encoders it can use on this computer.

### The marker

The marker is a red ring at the gaze point. Change it with `--radius`, `--thickness`,
`--color` (such as `yellow` or `#00ff00`) and `--opacity`. A thickness as large as the
radius gives a filled dot:

    glasses-gaze-overlay --color yellow --radius 40 --thickness 40 recordings/session

On frames with no recorded gaze point, no marker is drawn.

### Video quality and file size

The new video is encoded again, at about 1.5 times the bitrate of the original, so it
keeps close to the original picture quality. As a result it is around 50% larger than
the original video.

To get a file about the size of the original instead, at a small cost in sharpness:

    glasses-gaze-overlay --match-size recordings/session

To choose the bitrate yourself, use `--bitrate`, for example `--bitrate 8M`.
`--keyframe-interval` sets the largest number of frames between key frames.

### Decoding and encoding

The program reads and writes video with what is already on your computer. Windows and
macOS have this built in. On Linux it uses the `ffmpeg` program; if none is found, it
tells you what to install. The program does not connect to the network.

### Existing files and errors

An existing output file is not overwritten unless you add `--force`. If one recording in
a batch fails, the others are still processed, and the summary at the end lists each
failure and why. The program exits with a non-zero status if any recording failed.

## glasses-data-convert

Writes the data of a Glasses X recording, such as gaze, IMU and events, as JSON Lines or
CSV files. Use it to read the data in MATLAB, R, Excel or any other tool that cannot
read the recording's protobuf files.

### Quick start

Open a terminal in the `tobii-glassesx-tools` folder and give the program a recording
folder:

    glasses-data-convert path/to/20260825T080951Z

This writes a folder `20260825T080951Z-data` next to the recording folder, holding one
file for each data file in the recording, such as `gaze2d.jsonl` and
`glassesevents.jsonl`, and a copy of `recording.json`. The recording itself is never
changed.

For CSV instead:

    glasses-data-convert --format csv path/to/20260825T080951Z

### Recordings

Give the program the recording folder as it comes from Glasses X. It needs
`glassesdata.proto`, which describes the data files, and converts each of these that is
present:

| File | Contents |
| --- | --- |
| `gaze2d.pb.gz` | gaze point in the scene video |
| `gaze3d.pb.gz` | gaze origin and direction for each eye, and pupil size |
| `accelerometergyro.pb.gz` | acceleration and rotation of the glasses |
| `magnetometer.pb.gz` | magnetic field |
| `scenecameradata.pb.gz` | scene camera exposure settings |
| `glassesevents.pb.gz` | the recording's events |
| `userevents.pb.gz` | events added by an application during recording |
| `utcmapping.pb.gz` | recording time and UTC time |
| `geographiccoordinates.pb.gz` | location |

The [recording format guide](https://github.com/tobii/tobii-glassesx-api/blob/main/GX_App_Recording_Format_Guide.md) describes what each
field means. Every field in the recording is written, including fields that newer
recordings add, under the names the recording's `glassesdata.proto` gives them.

### JSON Lines

Each line of a `.jsonl` file is one record, as a JSON object. In MATLAB, read a file line
by line and decode each line with `jsondecode`; in Python, use `json.loads` on each line,
or `pandas.read_json(path, lines=True)`.

Timestamps and other 64-bit integers are written as strings, such as
`"timestamp_us":"1234567"`, because many JSON readers would otherwise round them.
Convert them with `str2double` in MATLAB or `int()` in Python.

### CSV

Each `.csv` file has a header line and one line per record. Nested values have dotted
column names, such as `gaze.x`. An empty cell means the value was not recorded. In
MATLAB, read a file with `readtable`; in Python, with `pandas.read_csv`.

A few data files hold lists of values, which do not fit in CSV columns. If a recording
has one, the program says so and asks for JSON Lines instead.

### Examples

Several recordings at once:

    glasses-data-convert recordings/*/

Write the results somewhere else:

    glasses-data-convert --output converted/ recordings/*/

Run `glasses-data-convert --help` for every option.

### Existing files and errors

An existing output folder is not replaced unless you add `--force`. If one recording in a
batch fails, the others are still converted, and the summary at the end lists each
failure and why. The program exits with a non-zero status if any recording failed.

A recording that ended abruptly may have a last record that is cut short. Everything
before it is written, and the program prints a warning naming the file.

## License

Apache-2.0; see [LICENSE](LICENSE). The programs use FFmpeg libraries, which are under
the LGPL; [NOTICE](NOTICE) says what is included and on which terms. Each release
includes the FFmpeg source and the files needed to rebuild the programs with your own
version of FFmpeg.

To build the tools from source, or to contribute, see [CONTRIBUTING.md](CONTRIBUTING.md).
