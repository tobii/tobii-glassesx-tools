cli_lib = static_library(
  'ggo-cli',
  'run.cpp',
  'options.cpp',
  'progress.cpp',
  dependencies: [version_dep, pipeline_dep, marker_dep],
  include_directories: include_directories('..'),
)

cli_dep = declare_dependency(
  link_with: cli_lib,
  include_directories: include_directories('..'),
)
