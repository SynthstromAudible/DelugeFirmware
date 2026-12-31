# Specs for the app's guest (src/app/guest.cpp) and its host (src/app/ui_host.cpp), over fakes of the ports they call
# (support/), against deluge_spec's app sources.
deluge_specs_driver(app_guest_specs TREES host NEON LIBRARIES deluge_spec deluge_midi deluge_music deluge_project deluge_dsp_fixed)
