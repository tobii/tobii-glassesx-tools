gaze_lib = static_library(
  'ggo-gaze',
  'selector.cpp',
  dependencies: [recording_types_dep],
  include_directories: include_directories('..'),
)

gaze_dep = declare_dependency(
  link_with: gaze_lib,
  dependencies: [recording_types_dep],
  include_directories: include_directories('..'),
)
