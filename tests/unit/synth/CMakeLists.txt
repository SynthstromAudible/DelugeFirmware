# Specs for classic's render tier's own pieces (src/instruments/classic/audio) against the tier alone. src/deluge
# is on the path for the classic param ids (modulation/params/param.h), as it is on the tier's own.
deluge_specs_driver(synth_drawing_specs TREES host LIBRARIES deluge_spec deluge_instruments_classic_audio
  INCLUDES ${DELUGE_REPO_ROOT}/src/deluge)
