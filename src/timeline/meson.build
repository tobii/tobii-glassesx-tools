timeline_lib = static_library(
  'ggo-timeline',
  'timeline.cpp',
  dependencies: [recording_types_dep],
  include_directories: include_directories('..'),
)

timeline_dep = declare_dependency(
  link_with: timeline_lib,
  dependencies: [recording_types_dep],
  include_directories: include_directories('..'),
)
