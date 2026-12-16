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
#include "plugin/resources/wav_reader.h"
#include "plugin/resources/seams.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace deluge::plugin::resources {

namespace {

constexpr uint16_t kPcm = 1;
constexpr uint16_t kFloat = 3;
constexpr uint16_t kExtensible = 0xFFFE;
constexpr uint32_t kDefaultCycle = 2048;

[[nodiscard]] uint32_t u16_at(std::span<const std::byte> b, std::size_t at) {
	return std::to_integer<uint32_t>(b[at]) | (std::to_integer<uint32_t>(b[at + 1]) << 8);
}
[[nodiscard]] uint32_t u32_at(std::span<const std::byte> b, std::size_t at) {
	return u16_at(b, at) | (u16_at(b, at + 2) << 16);
}
[[nodiscard]] bool tag_at(std::span<const std::byte> b, std::size_t at, std::string_view tag) {
	return std::memcmp(b.data() + at, tag.data(), 4) == 0;
}

struct Format {
	uint16_t tag = 0;
	uint32_t channels = 0;
	uint32_t bits = 0;
};

[[nodiscard]] bool readable(const Format& f) {
	if (f.channels == 0) {
		return false;
	}
	if (f.tag == kPcm) {
		return f.bits == 16 || f.bits == 24 || f.bits == 32;
	}
	return f.tag == kFloat && f.bits == 32;
}

/// Sample @p at (bytes in) as a float, by @p f.
[[nodiscard]] float sample_at(std::span<const std::byte> b, std::size_t at, const Format& f) {
	if (f.tag == kFloat) {
		const uint32_t u = u32_at(b, at);
		float x = 0.f;
		std::memcpy(&x, &u, sizeof x);
		return x;
	}
	switch (f.bits) {
	case 16:
		return static_cast<float>(static_cast<int16_t>(u16_at(b, at))) * 0x1p-15f;
	case 24: {
		const uint32_t u = u16_at(b, at) | (std::to_integer<uint32_t>(b[at + 2]) << 16);
		return static_cast<float>(static_cast<int32_t>(u << 8) >> 8) * 0x1p-23f;
	}
	default:
		return static_cast<float>(static_cast<int32_t>(u32_at(b, at))) * 0x1p-31f;
	}
}

/// A clm chunk's `<!>N`: N, or 0.
[[nodiscard]] uint32_t clm_cycle(std::span<const std::byte> text) {
	constexpr std::string_view kMark = "<!>";
	if (text.size() < kMark.size() || std::memcmp(text.data(), kMark.data(), kMark.size()) != 0) {
		return 0;
	}
	uint32_t n = 0;
	for (std::size_t i = kMark.size(); i < text.size() && i < kMark.size() + 6; ++i) {
		const auto c = std::to_integer<char>(text[i]);
		if (c < '0' || c > '9') {
			break;
		}
		n = (n * 10) + static_cast<uint32_t>(c - '0');
	}
	return n;
}

} // namespace

std::optional<FileSource::Samples> read_wav(std::span<const std::byte> bytes) {
	if (bytes.size() < 12 || !tag_at(bytes, 0, "RIFF") || !tag_at(bytes, 8, "WAVE")) {
		return std::nullopt;
	}
	std::optional<Format> format;
	std::span<const std::byte> data;
	bool has_data = false;
	uint32_t cycle = kDefaultCycle;
	std::size_t at = 12;
	while (at + 8 <= bytes.size()) {
		const uint32_t size = u32_at(bytes, at + 4);
		const std::size_t body = at + 8;
		if (size > bytes.size() - body) {
			return std::nullopt; // a chunk running past the file's end
		}
		const std::span<const std::byte> chunk = bytes.subspan(body, size);
		if (tag_at(bytes, at, "fmt ")) {
			if (size < 16) {
				return std::nullopt;
			}
			Format f{.tag = static_cast<uint16_t>(u16_at(chunk, 0)),
			         .channels = u16_at(chunk, 2),
			         .bits = u16_at(chunk, 14)};
			if (f.tag == kExtensible && size >= 26) {
				f.tag = static_cast<uint16_t>(u16_at(chunk, 24)); // the sub-format GUID's first two bytes
			}
			format = f;
		}
		else if (tag_at(bytes, at, "data")) {
			data = chunk;
			has_data = true;
		}
		else if (tag_at(bytes, at, "clm ")) {
			if (const uint32_t n = clm_cycle(chunk); n > 0) {
				cycle = n;
			}
		}
		at = body + size + (size & 1U);
	}
	if (!format || !has_data || !readable(*format)) {
		return std::nullopt;
	}
	const std::size_t width = format->bits / 8;
	const std::size_t frame = width * format->channels;
	FileSource::Samples out;
	out.cycle_size = cycle;
	out.samples.reserve(data.size() / frame);
	for (std::size_t i = 0; i + frame <= data.size(); i += frame) {
		out.samples.push_back(sample_at(data, i, *format));
	}
	return out;
}

} // namespace deluge::plugin::resources
