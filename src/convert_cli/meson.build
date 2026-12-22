convert_cli_lib = static_library(
  'ggo-convert-cli',
  'run.cpp',
  'options.cpp',
  dependencies: [version_dep, convert_dep, batch_dep],
  include_directories: include_directories('..'),
)

convert_cli_dep = declare_dependency(
  link_with: convert_cli_lib,
  dependencies: [version_dep, convert_dep, batch_dep],
  include_directories: include_directories('..'),
)
