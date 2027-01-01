/// @file
/// @brief The mod-matrix cases' host stand-in: setup and blocks that do nothing.
/// @details The device cases (src/deluge/bench/mod_matrix_cases.cpp) build a PatchCableSet and allocate from the app's
/// heaps, which the host specs do not link. These cover the list's names, lanes and line count.

#include "bench/cases.h"

#include <cstddef>

namespace deluge::bench {

// These cover the list, not the cases' behaviour.

void MatrixCase::setup(std::size_t /*n*/) {
}
void MatrixCase::block(std::size_t /*n*/) {
}
void PublishCase::setup(std::size_t /*n*/) {
}
void PublishCase::block(std::size_t /*n*/) {
}
void LaneEditCase::setup(std::size_t /*n*/) {
}
void LaneEditCase::block(std::size_t /*n*/) {
}
void SlotRecordCase::setup(std::size_t /*n*/) {
}
void SlotRecordCase::block(std::size_t /*n*/) {
}
void ParamStoreWriteHeldCase::setup(std::size_t /*n*/) {
}
void ParamStoreWriteHeldCase::block(std::size_t /*n*/) {
}
void OutputRecordCase::setup(std::size_t /*n*/) {
}
void OutputRecordCase::block(std::size_t /*n*/) {
}
void TopologyPublishCase::setup(std::size_t /*n*/) {
}
void TopologyPublishCase::block(std::size_t /*n*/) {
}
void ModelRetireCase::setup(std::size_t /*n*/) {
}
void ModelRetireCase::block(std::size_t /*n*/) {
}
void PlaysTakeCase::setup(std::size_t /*n*/) {
}
void PlaysTakeCase::block(std::size_t /*n*/) {
}
void MidiNotePlaysCase::setup(std::size_t /*n*/) {
}
void MidiNotePlaysCase::block(std::size_t /*n*/) {
}
void LongRowCase::setup(std::size_t /*n*/) {
}
void LongRowCase::block(std::size_t /*n*/) {
}
void EnvelopeCase::setup(std::size_t /*n*/) {
}
void EnvelopeCase::block(std::size_t /*n*/) {
}

} // namespace deluge::bench
