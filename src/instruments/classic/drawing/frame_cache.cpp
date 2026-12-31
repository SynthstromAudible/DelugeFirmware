/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

module deluge.instruments.classic.drawing;

import std.compat;

namespace deluge::instruments::classic::drawing {

namespace {

/// The caches, each beside its table (interaction tier only: no lock).
std::vector<std::pair<const void*, std::unique_ptr<FrameCache>>>& caches() {
	static std::vector<std::pair<const void*, std::unique_ptr<FrameCache>>> held;
	return held;
}

/// Fills @p out from @p frame_count frames of @p frame_len, sample i of frame f read by `read(f, i)`.
template <class Read>
void fill(uint32_t frame_count, uint32_t frame_len, FrameCache& out, const Read& read) {
	constexpr std::size_t kPoints = 128;
	const std::size_t count = std::max<uint32_t>(frame_count, 1);
	const std::size_t len = frame_len;
	for (std::size_t k = 0; k < out.frames.size(); ++k) {
		const auto frame = static_cast<std::size_t>(std::lround(static_cast<float>(k * (count - 1)) / 5.0F));
		for (std::size_t j = 0; j < kPoints; ++j) {
			if (len == 0) {
				out.frames[k][j] = 0.0F;
				continue;
			}
			const float x = static_cast<float>(j * len) / static_cast<float>(kPoints);
			const auto i0 = static_cast<std::size_t>(x);
			const float t = x - static_cast<float>(i0);
			const float a = read(frame, i0 % len);
			const float b = read(frame, (i0 + 1) % len);
			out.frames[k][j] = a + ((b - a) * t);
		}
	}
	++out.version;
}

} // namespace

void cache_frames(std::span<const float> table, uint32_t frame_count, uint32_t frame_len, FrameCache& out) {
	// A table shorter than it says reads silence past its end
	fill(frame_count, frame_len, out, [&](std::size_t f, std::size_t i) {
		const std::size_t at = (f * frame_len) + i;
		return at < table.size() ? table[at] : 0.0F;
	});
}

void cache_frames(std::span<const int16_t> table, uint32_t frame_count, uint32_t frame_len, uint32_t frame_stride,
                  float scale, FrameCache& out) {
	fill(frame_count, frame_len, out, [&](std::size_t f, std::size_t i) {
		const std::size_t at = (f * frame_stride) + i;
		return at < table.size() ? static_cast<float>(table[at]) * scale : 0.0F;
	});
}

FrameCache& frames_for(const void* table) {
	auto& held = caches();
	for (auto& [key, cache] : held) {
		if (key == table) {
			return *cache;
		}
	}
	held.emplace_back(table, std::make_unique<FrameCache>());
	return *held.back().second;
}

const FrameCache* frame_cache_for(const void* table) {
	for (const auto& [key, cache] : caches()) {
		if (key == table) {
			return cache.get();
		}
	}
	return nullptr;
}

void drop_frames(const void* table) {
	std::erase_if(caches(), [table](const auto& entry) { return entry.first == table; });
}

} // namespace deluge::instruments::classic::drawing
