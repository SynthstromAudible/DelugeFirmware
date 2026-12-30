# host/params

The runtime's param collections as the host numbers them: a collection's kind and an index. `rows.h` maps that
numbering onto the plugins' tables: the Deluge instrument's (`deluge.instruments.classic.params`) and the global
effectable's (`host/chains`). The param runtime (`src/deluge/modulation/params`) joins this directory when it leaves
`src/deluge`; until the engine is built from the model, which retires the kind-and-index numbering, it is a header.
