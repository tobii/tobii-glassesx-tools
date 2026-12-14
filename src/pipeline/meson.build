# FFmpeg comes from the prefix that scripts/build-ffmpeg.sh produced, named explicitly.
#
# It is deliberately not discovered. A machine's own FFmpeg is configured by someone
# else and may carry components we chose not to ship, so a build that quietly used it
# would produce a different program from the one released. Requiring the prefix means
# the mistake cannot be made silently.
ffmpeg_prefix = get_option('ffmpeg_prefix')

if ffmpeg_prefix == ''
  error(
    '''ffmpeg_prefix is not set.

Build FFmpeg, then name where it went:

    scripts/build-ffmpeg.sh
    meson setup build -Dffmpeg_prefix=$PWD/third_party/ffmpeg

The build does not search for an FFmpeg the machine already has: its configuration
is not ours, and using it would build a different program from the one released.
''',
  )
endif

ffmpeg_libs = []
foreach name : ['avformat', 'avcodec', 'swscale', 'avutil']
  ffmpeg_libs += cpp.find_library(
    name,
    dirs: [ffmpeg_prefix / 'lib'],
    required: true,
    static: true,
  )
endforeach

# Statically linked FFmpeg leaves the system libraries it calls to whoever links it.
# On Windows that includes the cryptography interface its random seed uses; elsewhere
# it is the maths and threading libraries.
# The operating system's own frameworks, which is where the H.264 encoder and decoder
# come from on macOS. Declared as link arguments because they are frameworks rather
# than libraries.
platform_encoder_args = []
if host_machine.system() == 'darwin'
  platform_encoder_args = [
    '-framework', 'VideoToolbox',
    '-framework', 'CoreMedia',
    '-framework', 'CoreVideo',
    '-framework', 'CoreFoundation',
  ]
endif

ffmpeg_system_libs = ['m', 'pthread']
if host_machine.system() == 'windows'
  # The last four are the operating system's own media interfaces, which is where the
  # H.264 encoder comes from on Windows.
  ffmpeg_system_libs = [
    'bcrypt', 'ws2_32', 'secur32', 'user32',
    'mfplat', 'mfuuid', 'mfreadwrite', 'ole32',
  ]
endif

foreach name : ffmpeg_system_libs
  found = cpp.find_library(name, required: false)
  if found.found()
    ffmpeg_libs += found
  endif
endforeach

ffmpeg_dep = declare_dependency(
  dependencies: ffmpeg_libs,
  # Angle-bracket includes, so these count as external and their warnings are not ours.
  compile_args: ['-I' + ffmpeg_prefix / 'include'],
  link_args: platform_encoder_args,
)

pipeline_lib = static_library(
  'ggo-pipeline',
  'source.cpp',
  'aac.cpp',
  'decoder.cpp',
  'decoder_ffmpeg.cpp',
  'decoder_mediafoundation.cpp',
  'decoder_videotoolbox.cpp',
  'composite.cpp',
  'writer.cpp',
  'encoder.cpp',
  'encoder_ffmpeg.cpp',
  'encoder_mediafoundation.cpp',
  'encoder_videotoolbox.cpp',
  'process.cpp',
  'h264.cpp',
  'transcode.cpp',
  dependencies: [ffmpeg_dep, recording_dep, marker_dep, timeline_dep, gaze_dep],
  include_directories: include_directories('..'),
)

pipeline_dep = declare_dependency(
  link_with: pipeline_lib,
  dependencies: [ffmpeg_dep, recording_dep, marker_dep, timeline_dep, gaze_dep],
  include_directories: include_directories('..'),
)
