zlib_dep = dependency('zlib', fallback: ['zlib', 'zlib_dep'])

# A full protobuf implementation: the schema is parsed at run time, which a lite
# runtime cannot do. A parser of our own was the alternative; one that was subtly wrong
# would read a recording through the wrong schema and produce confident, wrong output
# instead of an error, which is the failure reading the recording's own schema exists
# to prevent.
#
# The version alone does not tell us whether an installation can do this — a system
# package may omit the compiler headers while satisfying any version constraint. Test
# for the capability itself, and build our own when it is absent.
protobuf_dep = dependency('protobuf', version: '>=3.12', required: false)

if protobuf_dep.found() and not cpp.has_header(
    'google/protobuf/compiler/importer.h',
    dependencies: protobuf_dep,
  )
  message('Installed protobuf cannot parse schema text at run time; building our own.')
  protobuf_dep = disabler()
endif

if not protobuf_dep.found()
  protobuf_dep = subproject('protobuf').get_variable('protobuf_dep')
endif

# Third-party headers are compiled into our translation units, where our own warning
# settings would otherwise apply to them. Their warnings are not ours to fix.
protobuf_dep = protobuf_dep.as_system()
zlib_dep = zlib_dep.as_system()

recording_lib = static_library(
  'ggo-recording',
  'stream.cpp',
  'schema.cpp',
  'decode.cpp',
  'recording.cpp',
  dependencies: [zlib_dep, protobuf_dep],
  include_directories: include_directories('..'),
)

recording_dep = declare_dependency(
  link_with: recording_lib,
  dependencies: [zlib_dep, protobuf_dep],
  include_directories: include_directories('..'),
)

# The domain types are plain headers with no dependency of their own, so a module that
# only speaks in them need not link the recording library.
recording_types_dep = declare_dependency(include_directories: include_directories('..'))
