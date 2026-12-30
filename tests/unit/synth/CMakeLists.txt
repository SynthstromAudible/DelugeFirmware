# Specs for the synth library's own pieces (src/synth) against the library alone. src/deluge is on the path for the
# classic param ids (modulation/params/param.h), as it is on the synth's own.
deluge_specs_driver(synth_drawing_specs TREES host LIBRARIES deluge_spec deluge_synth
  INCLUDES ${DELUGE_REPO_ROOT}/src/deluge)
