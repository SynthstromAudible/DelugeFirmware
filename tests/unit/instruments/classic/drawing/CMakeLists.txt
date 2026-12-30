# Specs for classic's drawing data (src/instruments/classic/drawing, the glue's deluge.instruments.classic.drawing).
# src/deluge is on the path for the classic param ids (modulation/params/param.h), as it is on the glue's own.
deluge_specs_driver(instruments_classic_drawing_specs TREES host LIBRARIES deluge_spec deluge_instruments_classic
  INCLUDES ${DELUGE_REPO_ROOT}/src/deluge)
