# Specs for src/deluge/storage/song_preview: the preview's decode against the real deserializer stack on an
# in-memory card (mock_file_io.cpp, mock_storage.cpp), and the preview window's bound, so no other spec shares this
# binary. Both read the checked-in JSON song fixture under the checkout (support/test_paths.h).
deluge_specs_driver(deluge_storage_song_preview_specs TREES host NEON
  SOURCES
    ${DELUGE_REPO_ROOT}/src/deluge/storage/song_preview.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/storage/file_reader.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/runtime/app_loop.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/storage/Deserializer.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/storage/JsonDeserializer.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/io/file.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/storage_channel_mocks.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_file_io.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_storage.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_firmware_version.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_hal.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_critical_section.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/printf_sink.cpp
  LIBRARIES
    etl::etl
    deluge_serialization
    deluge_base
    deluge_base_numeric
    deluge_base_containers
    deluge_base_concurrency
    deluge_base_text # the deserializers' hex fields
    deluge_ui_gfx_grid
    deluge_ui_gfx_oled
    deluge_ui_widgets_core # definitions_cxx.hpp imports deluge.ui.widgets.core.metrics
    deluge_instruments_classic_public
    deluge_music
    deluge_midi
    deluge_dsp_fp
    deluge_synth_voice # the audio engine's header
    deluge_note_devices_arp # the param sets' headers
    deluge_instruments_classic_audio # the players' param reads import the matrix
  INCLUDES
    ${DELUGE_REPO_ROOT}/src
    ${DELUGE_REPO_ROOT}/src/deluge
    ${DELUGE_REPO_ROOT}/include
    ${DELUGE_REPO_ROOT}/tests/support/mocks
)
