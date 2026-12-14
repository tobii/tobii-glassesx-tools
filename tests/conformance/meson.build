# The corpus needs a program to run and an FFmpeg to decode the result with, neither of
# which is a build-time dependency. Where either is absent the test reports itself
# skipped rather than failing: a machine that cannot encode cannot be asked to.
python = find_program('python3', required: false)
ffprobe = find_program('ffprobe', required: false)

if get_option('conformance') and python.found() and ffprobe.found()
  test(
    'conformance',
    python,
    args: [meson.current_source_dir() / 'runner' / 'run.py', overlay_executable],
    suite: 'conformance',
    timeout: 600,
    depends: overlay_executable,
  )
endif
