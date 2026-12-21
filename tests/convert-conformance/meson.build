# The converter's corpus needs nothing but Python to run, so unlike the overlay's it is
# built with or without the overlay. Without Python it is not registered at all.
convert_python = find_program('python3', required: false)

if get_option('conformance') and convert_python.found()
  test(
    'convert-conformance',
    convert_python,
    args: [meson.current_source_dir() / 'runner' / 'run.py', convert_executable],
    suite: 'conformance',
    timeout: 300,
    depends: convert_executable,
  )
endif
