project(
  'tobii-glassesx-tools',
  'cpp',
  version: '0.3.1',
  license: 'Apache-2.0',
  meson_version: '>=0.63.0',
  default_options: [
    'cpp_std=c++20',
    'warning_level=3',
    'default_library=static',
  ],
)

cpp = meson.get_compiler('cpp')

# Warnings are errors in our code and only in our code. Setting werror as a project
# default would propagate into every dependency, whose warning cleanliness varies by
# compiler and version and is not ours to fix. add_project_arguments does not cross
# into subprojects, which is exactly the scope we want.
if cpp.get_id() == 'msvc'
  # The Microsoft library warns that the standard C functions are unsafe and offers its
  # own instead. We use the portable ones deliberately, so the warning is not advice we
  # can take.
  add_project_arguments('-D_CRT_SECURE_NO_WARNINGS', language: 'cpp')
endif

if cpp.get_id() == 'msvc'
  # Marking a dependency's includes as "system" does not reach MSVC: Meson emits plain
  # /I for them, so there is nothing for an external warning level to apply to. Angle
  # brackets are the reliable division instead — this project includes its own headers
  # with quotes and every dependency's with angle brackets, so treating angle-bracket
  # includes as external draws the line in exactly the right place.
  add_project_arguments('/external:anglebrackets', '/external:W0', language: 'cpp')
endif

# Warnings are fatal for this project's own code, and only for it. Meson's built-in
# werror option would be the obvious way to say that, but it reaches the subprojects
# too, and their warnings are not ours to answer for: turning it on stopped the build
# in abseil. Hence a switch of our own, which a release build on a compiler we did not
# choose can turn off without also silencing the three that we did.
if get_option('strict')
  if cpp.get_id() == 'msvc'
    add_project_arguments('/WX', language: 'cpp')
  else
    add_project_arguments('-Werror', language: 'cpp')
  endif
endif

# Generated into the build root, so it is carried by a dependency rather than by
# every module repeating the include path.
version_dep = declare_dependency(
  sources: configure_file(
    configuration: configuration_data({'VERSION': meson.project_version()}),
    input: 'src/version.hpp.in',
    output: 'version.hpp',
  ),
  include_directories: include_directories('.'),
)

# Every module is a static library exposing an include directory, so a unit test
# links exactly the module under test and nothing else.
subdir('src/batch')
subdir('src/recording')
subdir('src/timeline')
subdir('src/gaze')
subdir('src/marker')
subdir('src/convert')
subdir('src/convert_cli')

# Without this, both programs fail on Windows for a recording whose path holds letters
# outside the system's own language: see the manifest itself. Embedded by the linker,
# which merges it with the one it writes anyway.
manifest_link_args = []
manifest_files = []
if host_machine.system() == 'windows' and cpp.get_argument_syntax() == 'msvc'
  manifest_link_args = [
    '/MANIFEST:EMBED',
    '/MANIFESTINPUT:' + meson.current_source_dir() / 'src' / 'utf8.manifest',
  ]
  manifest_files = files('src/utf8.manifest')
endif

convert_executable = executable(
  'glasses-data-convert',
  'src/convert_main.cpp',
  dependencies: [convert_cli_dep],
  link_args: manifest_link_args,
  link_depends: manifest_files,
  install: true,
)

# The overlay is the one program that needs FFmpeg, and FFmpeg takes a while to build.
# Leaving the overlay out is something to ask for, never something that happens because
# FFmpeg is missing: a release built without it would quietly lack a program.
build_overlay = get_option('overlay')

if build_overlay
  subdir('src/pipeline')
  subdir('src/cli')

  overlay_executable = executable(
    'glasses-gaze-overlay',
    'src/main.cpp',
    dependencies: [cli_dep],
    link_args: manifest_link_args,
    link_depends: manifest_files,
    install: true,
  )
endif

subdir('tests/unit')
subdir('tests/convert-conformance')

if build_overlay
  subdir('tests/conformance')
endif
