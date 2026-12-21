catch2 = dependency('catch2-with-main', fallback: ['catch2', 'catch2_with_main_dep'])

unit_tests = {
  'batch-arguments': {'sources': ['batch_arguments_test.cpp'], 'deps': [batch_dep, zlib_dep]},
  'recording-stream': {'sources': ['recording_stream_test.cpp'], 'deps': [recording_dep]},
  'recording-schema': {'sources': ['recording_schema_test.cpp'], 'deps': [recording_dep]},
  'recording-decode': {'sources': ['recording_decode_test.cpp'], 'deps': [recording_dep]},
  'recording-open': {'sources': ['recording_open_test.cpp'], 'deps': [recording_dep]},
  'timeline': {'sources': ['timeline_test.cpp'], 'deps': [timeline_dep]},
  'gaze': {'sources': ['gaze_selector_test.cpp'], 'deps': [gaze_dep]},
  'marker': {'sources': ['marker_test.cpp'], 'deps': [marker_dep]},
  'convert-sidecars': {'sources': ['convert_sidecars_test.cpp'], 'deps': [convert_dep]},
  'convert-json': {'sources': ['convert_json_test.cpp'], 'deps': [convert_dep]},
  'convert-csv': {'sources': ['convert_csv_test.cpp'], 'deps': [convert_dep]},
  'convert-recording': {'sources': ['convert_recording_test.cpp'], 'deps': [convert_dep]},
  'convert-cli': {'sources': ['convert_cli_test.cpp'], 'deps': [convert_cli_dep]},
}

if build_overlay
  unit_tests += {
    'cli': {'sources': ['cli_test.cpp'], 'deps': [cli_dep]},
    'cli-options': {'sources': ['cli_options_test.cpp'], 'deps': [cli_dep, marker_dep]},
    'cli-progress': {'sources': ['cli_progress_test.cpp'], 'deps': [cli_dep]},
    'pipeline-composite': {'sources': ['pipeline_composite_test.cpp'], 'deps': [pipeline_dep, marker_dep]},
    'pipeline-encoder': {'sources': ['pipeline_encoder_test.cpp'], 'deps': [pipeline_dep]},
    'pipeline-h264': {'sources': ['pipeline_h264_test.cpp'], 'deps': [pipeline_dep]},
    'pipeline-aac': {'sources': ['pipeline_aac_test.cpp'], 'deps': [pipeline_dep]},
    'pipeline-decoder': {'sources': ['pipeline_decoder_test.cpp'], 'deps': [pipeline_dep]},
    'pipeline-output-path': {'sources': ['pipeline_output_path_test.cpp'], 'deps': [pipeline_dep]},
  }
endif

foreach name, spec : unit_tests
  test(
    name,
    executable(
      name + '-test',
      spec['sources'],
      dependencies: spec['deps'] + [catch2],
      include_directories: include_directories('.'),
      # Where the conformance corpus is, for the tests that decode one of its videos.
      cpp_args: ['-DGGO_SOURCE_ROOT="' + meson.project_source_root().replace('\\', '/') + '"'],
    ),
    suite: 'unit',
    protocol: 'tap',
    args: ['--reporter', 'tap'],
  )
endforeach
