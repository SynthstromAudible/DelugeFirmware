# Specs for src/deluge/model/instrument/slice_core.cpp: the slicer's audition through the real SliceCore, in the world
# mock_slicer_env.cpp builds for it, so no other spec shares this binary. DEFINITIONS: libstdc++'s parallel backend
# (oneTBB) pulls in <immintrin.h>, which collides with SIMDe's NEON names; the firmware has no TBB, so the serial
# backend. mock_storage.cpp supplies the
# deluge::memory::dealloc that slice_core.cpp reaches; it constructs the global XML/JSON deserializers, hence
# file_reader, the deserializers, io/file, their channel, file-io and firmware-version stand-ins, and
# deluge_serialization. model_hooks_for_tests.cpp gives the lanes the record holds their model memory. The range Edit the audition makes reads the record through the instrument's state access.
deluge_specs_driver(deluge_model_slice_core_specs TREES host NEON
  SOURCES
    ${DELUGE_REPO_ROOT}/src/deluge/model/instrument/slice_core.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_slicer_env.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_hal.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_critical_section.cpp
    ${DELUGE_REPO_ROOT}/src/project/node_state.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/model_hooks_for_tests.cpp
    ${DELUGE_REPO_ROOT}/src/project/lane_write_scope.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/runtime/app_loop.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_song.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_storage.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/storage/file_reader.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/storage/Deserializer.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/storage/JsonDeserializer.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/io/file.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/storage_channel_mocks.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_file_io.cpp
    ${DELUGE_REPO_ROOT}/tests/support/mocks/mock_firmware_version.cpp
  LIBRARIES
    etl::etl
    deluge_ui_gfx_oled
    deluge_ui_widgets_core # definitions_cxx.hpp imports deluge.ui.widgets.core.metrics
    deluge_instruments_classic_public
    deluge_ui_gfx_grid
    deluge_serialization
    deluge_instruments_classic
    deluge_base_notify
    deluge_music
    deluge_midi
    deluge_base_profile # the render stats sound.h reaches
    deluge_base_text # the deserializers' hex fields
    deluge_synth_source # the sound's header reaches the synth's sources, engines and voice
    deluge_synth_engine
    deluge_synth_voice
    deluge_note_devices_arp # the param sets' headers
    deluge_project # the transaction the edit headers import
  INCLUDES
    ${DELUGE_REPO_ROOT}/src
    ${DELUGE_REPO_ROOT}/src/deluge
    ${DELUGE_REPO_ROOT}/include
    ${DELUGE_CRATE_INCLUDE_DIRS}  # the crates' C headers the sample headers include
    ${DELUGE_REPO_ROOT}/tests/support/mocks
  DEFINITIONS
    _GLIBCXX_USE_TBB_PAR_BACKEND=0
)
