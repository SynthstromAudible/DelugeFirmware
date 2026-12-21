# Specs for src/ui/views/waveform/: the peak reads, bars and brightness, and the view's opens, scrolls and zooms, with the inputs main got wrong pinned (the Qn examples).
# The arm tree runs the device's code generation. The division helpers' specs are tests/unit/base's.
deluge_specs_driver(ui_views_waveform_specs TREES host arm
  LIBRARIES deluge_ui_views_waveform)
