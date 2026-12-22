# Specs for the app (src/deluge), each at its subsystem's path below this directory (util/, storage/, model/, gui/,
# ...), against deluge_spec's app sources and fakes. A subsystem directory with its own CMakeLists.txt builds its own
# driver.
# SOURCES: the app files only these specs reach (value scaling, name order, load steps, the external
# clock's output schedule, iterance and its legacy migration with the preset tables it reads, the DX7 cartridge's sysex
# parser, the render scratch's accessors, the short labels' lookup), compiled here rather than in deluge_spec, so the other drivers do not carry
# them. NEON: the render scratch's header reaches the filter set, which is Argon.
# The song-preview deferral spec reads the load UI's sources under DELUGE_REPO_ROOT, which deluge_spec defines.
deluge_specs_driver(app_specs TREES host NEON
  SOURCES
    ${DELUGE_REPO_ROOT}/src/deluge/util/value_scaling.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/util/name_compare.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/storage/load/navigation_step.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/playback/clock_output_scheduler.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/util/lookuptables/preset_tables.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/storage/DX7Cartridge.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/util/colour_seed.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/processing/render_scratch.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/gui/l10n/short_label.cpp
  LIBRARIES deluge_spec deluge_midi deluge_music deluge_project deluge_dsp_fixed)
