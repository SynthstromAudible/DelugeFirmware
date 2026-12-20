#pragma once

/// @file
/// @brief The fixtures of the sample items: a `Sample` with its peak index seeded, and the eight
///        oscillator configurations the relevance predicates are asked under.

#include "memory/heaps.h"
#include "model/sample/sample.h"
#include "peak_seed.h"
#include "storage/cluster/cluster.h"
#include "storage/multi_range/multisample_range.h"

#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>

namespace deluge::ui::scenes::spec::sampleitems {

inline constexpr size_t kClusterSize = 32768;
inline constexpr int32_t kBytesPerFrame = 2;

/// @brief A `Sample` with its peak index seeded, so nothing reads the card.
///
/// The samples the marker examples open are 32 and 64 clusters long: different enough that `WaveformView::max_zoom()`
/// tells them apart.
inline Sample* make_sample(int32_t num_clusters) {
	Cluster::set_size(kClusterSize);
	const uint64_t length = static_cast<uint64_t>(kClusterSize) * num_clusters / kBytesPerFrame;

	// Placed in the deluge heap and never freed -- `song_fixture.h`'s own rule, and for its reason.
	void* memory = deluge::memory::alloc_fast(sizeof(Sample));
	auto* s = new (memory) Sample();
	s->byteDepth = 2;
	s->numChannels = 1;
	s->sampleRate = 44100;
	s->audioDataStartPosBytes = 0;
	s->audioDataLengthBytes = length * kBytesPerFrame;
	s->lengthInSamples = length;
	peak_seed::seed_peaks(*s, [&](int32_t i) {
		return std::pair<int8_t, int8_t>{static_cast<int8_t>(static_cast<int8_t>(-(16 + i))),
		                                 static_cast<int8_t>(static_cast<int8_t>(16 + i))};
	});
	return s;
}

} // namespace deluge::ui::scenes::spec::sampleitems
