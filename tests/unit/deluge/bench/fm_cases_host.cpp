/// @file
/// @brief The FM engine cases' host stand-in: setup and blocks that do nothing.
/// @details The device cases (src/deluge/bench/fm_cases.cpp) render through engines::FMEngine and the synth voice's
/// types, which the host specs do not link. They check the fm list's names, lanes and line count through these, and
/// the device run is where each case is timed.

#include "bench/cases.h"

#include <cstddef>

namespace deluge::bench {

// These cover the list, not the case's behaviour.

void FmCase::setup(std::size_t /*n*/) {
}

void FmCase::block(std::size_t /*n*/) {
}

} // namespace deluge::bench
