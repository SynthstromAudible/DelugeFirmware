# Specs for src/deluge/io/debug: the pad-grid crash pattern, against a recording board (the pattern is in deluge_spec),
# the event drain's sysex framing (event_packet.cpp, apart from the MIDI engine the drain's job sends through), and the
# halt screen (halt_screen.cpp, apart from the hook that shows it). Its own driver, beside the deluge::io one.
deluge_specs_driver(io_debug_specs TREES host
  SOURCES ${DELUGE_REPO_ROOT}/src/deluge/io/debug/event_packet.cpp ${DELUGE_REPO_ROOT}/src/deluge/io/debug/halt_screen.cpp
  LIBRARIES deluge_spec deluge_midi deluge_ui_gfx_oled)
