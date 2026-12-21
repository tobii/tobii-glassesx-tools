# Asking the system not to sleep during a run is a power management call, which macOS
# keeps in a framework of its own.
cli_link_args = []
if host_machine.system() == 'darwin'
  cli_link_args = ['-framework', 'IOKit', '-framework', 'CoreFoundation']
endif

cli_lib = static_library(
  'ggo-cli',
  'run.cpp',
  'keep_awake.cpp',
  'options.cpp',
  'progress.cpp',
  dependencies: [version_dep, pipeline_dep, marker_dep, batch_dep],
  include_directories: include_directories('..'),
)

cli_dep = declare_dependency(
  link_with: cli_lib,
  link_args: cli_link_args,
  include_directories: include_directories('..'),
)
