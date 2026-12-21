# Reading the recording directories named on a command line, the same way for every
# program here.
batch_lib = static_library(
  'ggo-batch',
  'arguments.cpp',
  include_directories: include_directories('..'),
)

batch_dep = declare_dependency(
  link_with: batch_lib,
  include_directories: include_directories('..'),
)
