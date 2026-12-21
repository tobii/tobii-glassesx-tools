# The converter's core: reading a recording's data files through its own schema and
# writing each record as text. No FFmpeg: the converter never touches the video.
convert_lib = static_library(
  'ggo-convert',
  'sidecars.cpp',
  'fields.cpp',
  'json.cpp',
  'csv.cpp',
  'convert.cpp',
  dependencies: [recording_dep],
  include_directories: include_directories('..'),
)

convert_dep = declare_dependency(
  link_with: convert_lib,
  dependencies: [recording_dep],
  include_directories: include_directories('..'),
)
