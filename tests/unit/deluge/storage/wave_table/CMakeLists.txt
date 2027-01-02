# Specs for the float wavetable's loader half (src/deluge/storage/wave_table/float_*): the card cache's record, its
# reads and writes, and FloatWaveTable. The card I/O runs on the in-memory file_io mock (tests/support/mocks), as the
# io specs do; the build links the float DSP library.
set(_app ${DELUGE_REPO_ROOT}/src/deluge)
deluge_specs_driver(float_wave_table_specs TREES host
  SOURCES
    ${_app}/storage/wave_table/float_table_cache.cpp
    ${_app}/storage/wave_table/float_table.cpp
    ${_app}/storage/wave_table/float_table_cache_io.cpp
    ${_app}/storage/audio/audio_file_vector.cpp
    ${_app}/storage/wave_table/indexed_block_reader.cpp
    host_memory.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_file_io.cpp
    ${_app}/io/file.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/storage_channel_mocks.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_hal.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_critical_section.cpp
  # definitions_cxx.hpp imports deluge.ui.gfx.oled.metrics, deluge.ui.widgets.core.metrics and
  # deluge.instruments.classic.types
  LIBRARIES deluge_dsp_fp deluge_ui_gfx_oled deluge_ui_widgets_core deluge_instruments_classic_public
            deluge_serialization
  INCLUDES
    ${DELUGE_REPO_ROOT}/include
    ${_app}
    ${DELUGE_REPO_ROOT}/src
    ${DELUGE_REPO_ROOT}/tests/support/mocks
    ${DELUGE_REPO_ROOT}/src/storage/stream/include # deluge_storage_stream.h (file_byte_source.h, header only)
)
