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

module;

#include "plugin/types/interpolation_mode.h"

export module deluge.instruments.classic.state:source;

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.types;

export namespace deluge::instruments::classic::state {

/// @brief A pitch offset: semitones and cents.
struct Tuning {
	int16_t transpose{0}; ///< semitones
	int8_t cents{0};      ///< −50..50
	bool operator==(const Tuning&) const = default;
};

/// @brief Where an oscillator's phase starts a note: none for one that runs free.
using Retrigger = std::optional<dsp::UQ<32>>;

/// @brief A retrigger phase word that means free-running: the oscillator's phase carries on from note to note. The
/// file writes it (as -1), and the render reads it as a phase too: the block controls add it where they add a
/// retriggered oscillator's phase (its sync restart, the VA shapes' and the wavetable's offsets).
constexpr uint32_t kFreeRunningPhase = 0xFFFFFFFF;

/// @brief An oscillator's pitch: its tuning and where each note starts it.
struct Pitch {
	Tuning tuning;
	Retrigger retrigger;
	bool operator==(const Pitch&) const = default;
};

/// @brief A virtual-analog oscillator's wave.
enum class VaShape : uint8_t { Sine, Triangle, Square, AnalogSquare, Saw, AnalogSaw, Supersaw };

/// @brief What a virtual-analog oscillator saves.
struct VaState {
	Pitch pitch;
	VaShape shape{VaShape::Square};
	bool operator==(const VaState&) const = default;
};

/// @brief The part of a sample a range plays, in samples; a loop point of 0 is none.
struct SampleZone {
	uint64_t start{0};
	uint64_t end{0};
	uint32_t loop_start{0};
	uint32_t loop_end{0};
	bool operator==(const SampleZone&) const = default;
};

/// @brief One key-split range of a source: the highest note it covers, its file, and for a sample the zone it plays
/// and its own tuning (a wavetable's range has only the note and the file).
struct SourceRange {
	int16_t top_note{0};
	std::string file_path;
	SampleZone zone;
	Tuning tuning;
	bool operator==(const SourceRange&) const = default;
};

/// @brief What a wavetable oscillator saves.
struct WavetableState {
	Pitch pitch;
	std::vector<SourceRange> ranges;
	bool operator==(const WavetableState&) const = default;
};

/// @brief The furthest a manual time-stretch amount moves a sample's speed either way, in semitones: the render's
/// speed table covers −48..48 and nothing past it.
constexpr int32_t kTimeStretchAmountLimit = 48;
static_assert(kTimeStretchAmountLimit <= std::numeric_limits<int8_t>::max());

/// @brief A manual time-stretch amount, held to ±kTimeStretchAmountLimit.
/// @param amount The amount as given, any integer.
/// @return The amount within the range the render plays.
constexpr int8_t time_stretch_amount_within(int32_t amount) {
	return static_cast<int8_t>(std::clamp(amount, -kTimeStretchAmountLimit, kTimeStretchAmountLimit));
}

/// @brief How a sample oscillator plays its ranges.
struct SamplePlayback {
	types::SampleRepeatMode repeat_mode{types::SampleRepeatMode::Cut};
	int8_t time_stretch_amount{0}; ///< semitones, ±kTimeStretchAmountLimit
	plugin::InterpolationMode interpolation{plugin::InterpolationMode::Smooth};
	bool pitch_and_speed_independent{false};
	bool reversed{false};
	bool operator==(const SamplePlayback&) const = default;
};

/// @brief What a sample oscillator saves: how it plays and its ranges, which carry their own tuning, so it has no
/// pitch of its own.
struct SampleState {
	SamplePlayback playback;
	std::vector<SourceRange> ranges;
	bool operator==(const SampleState&) const = default;
};

/// @brief A DX7 voice: its 156 bytes, the engine it renders in (0 auto, 1 modern, 2 MkI) and its random detune.
struct DxPatch {
	std::array<uint8_t, 156> params{};
	uint8_t engine_mode{0};
	int32_t random_detune{0};
	bool operator==(const DxPatch&) const = default;
};

/// @brief What the DX7 engine saves: its pitch and its voice, none for one read without its own (its runtime makes the
/// init voice, which loading records).
struct Dx7State {
	Pitch pitch;
	std::optional<DxPatch> patch;
	bool operator==(const Dx7State&) const = default;
};

/// @brief What a live-input oscillator saves.
struct InputState {
	Pitch pitch;
	dsp::ChannelSelect channels{dsp::ChannelSelect::Left};
	bool operator==(const InputState&) const = default;
};

/// @brief What one oscillator slot saves: one kind's state.
using SlotState = std::variant<VaState, WavetableState, SampleState, InputState>;

/// @brief The heap @p range holds: its file path's, when the path is too long to keep inside the string.
[[nodiscard]] inline std::size_t heap_bytes(const SourceRange& range) noexcept {
	const auto* const inside = reinterpret_cast<const char*>(&range.file_path);
	const char* const text = range.file_path.data();
	const bool inline_text = text >= inside && text < inside + sizeof(std::string);
	return inline_text ? 0 : range.file_path.capacity() + 1;
}

/// @brief The heap @p ranges hold: the vector's buffer and each range's.
[[nodiscard]] inline std::size_t heap_bytes(const std::vector<SourceRange>& ranges) noexcept {
	std::size_t bytes = ranges.capacity() * sizeof(SourceRange);
	for (const SourceRange& range : ranges) {
		bytes += heap_bytes(range);
	}
	return bytes;
}

/// @brief The heap @p slot holds: a wavetable's or a sample's ranges.
[[nodiscard]] inline std::size_t heap_bytes(const SlotState& slot) noexcept {
	if (const auto* wavetable = std::get_if<WavetableState>(&slot)) {
		return heap_bytes(wavetable->ranges);
	}
	if (const auto* sample = std::get_if<SampleState>(&slot)) {
		return heap_bytes(sample->ranges);
	}
	return 0;
}

} // namespace deluge::instruments::classic::state
