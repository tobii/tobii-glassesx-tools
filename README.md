# tobii-glassesx-tools

Command-line tools for recordings made with Tobii Glasses X.

| Tool | What it does |
| --- | --- |
| [`glasses-gaze-overlay`](#glasses-gaze-overlay) | Draws the wearer's gaze point onto a recording's scene video |

## Download

Download the archive for your computer from the
[releases page](https://github.com/tobii/tobii-glassesx-tools/releases):

| Platform | Requirements |
| --- | --- |
| Windows | 64-bit (x86_64) |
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

## License

Apache-2.0; see [LICENSE](LICENSE). The programs use FFmpeg libraries, which are under
the LGPL; [NOTICE](NOTICE) says what is included and on which terms. Each release
includes the FFmpeg source and the files needed to rebuild the programs with your own
version of FFmpeg.

To build the tools from source, or to contribute, see [CONTRIBUTING.md](CONTRIBUTING.md).
