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

#include "serialization/tree.h"

module deluge.instruments.modern.codec;

import std.compat;
import deluge.dsp.fp.warp;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;
import deluge.serialization.value;

namespace deluge::instruments::modern::codec {

// The warp row: each oscillator's shape, slots and SUPER count, the noise and the tone.

namespace {

namespace warp = dsp::fp::warp;
using audio::pool::Modulator;

/// The words a state writes for each enum value, in the enum's order.
constexpr std::array<std::string_view, 6> kWarpShapeWords{"saw",   "triangle",  "sine",
                                                          "pulse", "wavetable", "wavetable2d"};
constexpr std::array<std::string_view, 14> kModeWords{"off",  "fmLinear", "fmPhase",   "syncHard", "syncRatio",
                                                      "ring", "am",       "pwSqueeze", "pwAsym",   "pwHarmonic",
                                                      "fold", "drive",    "super",     "scan"};
constexpr std::array<std::string_view, 4> kModulatorWords{"otherOsc", "self", "noise", "sine"};
static_assert(std::to_underlying(warp::Shape::WAVETABLE_2D) + 1 == kWarpShapeWords.size());
static_assert(std::to_underlying(warp::Mode::SCAN) + 1 == kModeWords.size());
static_assert(std::to_underlying(Modulator::Sine) + 1 == kModulatorWords.size());
template <class E, std::size_t N>
[[nodiscard]] serialization::Value word(const std::array<std::string_view, N>& words, E value) {
	return serialization::Value::make_text(std::string{words[static_cast<std::size_t>(value)]});
}
/// The enum value @p node names, or nullopt.
template <class E, std::size_t N>
[[nodiscard]] std::optional<E> read_word(const std::array<std::string_view, N>& words,
                                         const serialization::Value* node) {
	const std::string* text = serialization::text_of(node);
	if (text == nullptr) {
		return std::nullopt;
	}
	for (std::size_t i = 0; i < N; ++i) {
		if (*text == words[i]) {
			return static_cast<E>(i);
		}
	}
	return std::nullopt;
}
/// Reads one oscillator's choices from @p o into @p osc, keeping what it lacks.
void decode_osc(const serialization::Value& o, audio::pool::WarpOscSound& osc) {
	if (const auto shape = read_word<warp::Shape>(kWarpShapeWords, o.find("shape"))) {
		osc.shape = *shape;
	}
	if (const serialization::Value* slots = o.find("slots"); slots != nullptr && slots->is_array()) {
		for (std::size_t s = 0; s < std::min<std::size_t>(2, slots->items().size()); ++s) {
			const serialization::Value& sl = slots->items()[s];
			if (const auto mode = read_word<warp::Mode>(kModeWords, sl.find("mode"))) {
				osc.slots[s].mode = *mode;
			}
			if (const auto m = read_word<Modulator>(kModulatorWords, sl.find("modulator"))) {
				osc.slots[s].modulator = *m;
			}
		}
	}
	if (const auto count = serialization::int_of(o.find("superCount"))) {
		osc.super_count =
		    static_cast<uint8_t>(std::clamp<int32_t>(*count, 1, static_cast<int32_t>(warp::kSuperCopies)));
	}
}

} // namespace

serialization::Value RowCodec<audio::rows::WarpRow>::encode(const audio::rows::WarpRow::Sound& sound) {
	auto out = serialization::Value::make_map();
	for (std::size_t k = 0; k < 2; ++k) {
		const audio::pool::WarpOscSound& osc = sound.osc[k];
		auto o = serialization::Value::make_map();
		o.set("shape", word(kWarpShapeWords, osc.shape));
		auto slots = serialization::Value::make_array();
		for (const audio::pool::WarpSlotSound& slot : osc.slots) {
			auto sl = serialization::Value::make_map();
			sl.set("mode", word(kModeWords, slot.mode));
			sl.set("modulator", word(kModulatorWords, slot.modulator));
			slots.append(std::move(sl));
		}
		o.set("slots", std::move(slots));
		o.set("superCount", serialization::Value::make_integer(osc.super_count));
		out.set(k == 0 ? "osc1" : "osc2", std::move(o));
	}
	out.set("noise", serialization::Value::make_integer(sound.noise ? 1 : 0));
	encode_tone(sound.tone, out);
	return out;
}

bool RowCodec<audio::rows::WarpRow>::decode(const serialization::Value& value, audio::rows::WarpRow::Sound& sound) {
	if (!value.is_map()) {
		return false;
	}
	for (std::size_t k = 0; k < 2; ++k) {
		if (const serialization::Value* o = value.find(k == 0 ? "osc1" : "osc2"); o != nullptr && o->is_map()) {
			decode_osc(*o, sound.osc[k]);
		}
	}
	if (const auto noise = serialization::int_of(value.find("noise"))) {
		sound.noise = *noise != 0;
	}
	decode_tone(value, sound.tone);
	return true;
}

// The Wavetable FM row: each operator's on, shape and fixed pitch, the phase and position cells and the tone.

namespace {

using audio::pool::kWfmOps;

constexpr std::array<std::string_view, 2> kWfmShapeWords{"sine", "wavetable"};
/// A 6 × 6 mask as rows of 0 and 1.
[[nodiscard]] serialization::Value encode_mask(const audio::pool::CellMask& m) {
	auto rows = serialization::Value::make_array();
	for (const auto& row : m) {
		auto r = serialization::Value::make_array();
		for (const bool on : row) {
			r.append(serialization::Value::make_integer(on ? 1 : 0));
		}
		rows.append(std::move(r));
	}
	return rows;
}
/// Reads a mask written by encode_mask into @p m, keeping cells it lacks. @return false on a value that is no array.
[[nodiscard]] bool decode_mask(const serialization::Value& v, audio::pool::CellMask& m) {
	if (!v.is_array()) {
		return false;
	}
	for (std::size_t j = 0; j < std::min(v.items().size(), kWfmOps); ++j) {
		const serialization::Value& row = v.items()[j];
		if (!row.is_array()) {
			return false;
		}
		for (std::size_t i = 0; i < std::min(row.items().size(), kWfmOps); ++i) {
			if (const auto on = serialization::int_of(row.items().data() + i)) {
				m[j][i] = *on != 0;
			}
		}
	}
	return true;
}
/// Reads one operator's choices from @p o into @p op, keeping what it lacks.
void decode_op(const serialization::Value& o, audio::pool::WfmOpSound& op) {
	if (const auto on = serialization::int_of(o.find("on"))) {
		op.on = *on != 0;
	}
	if (const std::string* shape = serialization::text_of(o.find("shape"))) {
		if (*shape == kWfmShapeWords[0]) {
			op.shape = audio::pool::WfmShape::Sine;
		}
		else if (*shape == kWfmShapeWords[1]) {
			op.shape = audio::pool::WfmShape::Wavetable;
		}
	}
	if (const auto fixed = serialization::int_of(o.find("fixed"))) {
		op.fixed = *fixed != 0;
	}
}

} // namespace

serialization::Value RowCodec<audio::rows::WfmRow>::encode(const audio::rows::WfmRow::Sound& sound) {
	auto out = serialization::Value::make_map();
	auto ops = serialization::Value::make_array();
	for (const audio::pool::WfmOpSound& op : sound.ops) {
		auto o = serialization::Value::make_map();
		o.set("on", serialization::Value::make_integer(op.on ? 1 : 0));
		o.set("shape", serialization::Value::make_text(std::string{kWfmShapeWords[std::to_underlying(op.shape)]}));
		o.set("fixed", serialization::Value::make_integer(op.fixed ? 1 : 0));
		ops.append(std::move(o));
	}
	out.set("ops", std::move(ops));
	out.set("phase", encode_mask(sound.phase_cells));
	out.set("position", encode_mask(sound.position_cells));
	encode_tone(sound.tone, out);
	return out;
}

bool RowCodec<audio::rows::WfmRow>::decode(const serialization::Value& value, audio::rows::WfmRow::Sound& sound) {
	if (!value.is_map()) {
		return false;
	}
	if (const serialization::Value* ops = value.find("ops"); ops != nullptr) {
		if (!ops->is_array()) {
			return false;
		}
		for (std::size_t k = 0; k < std::min(ops->items().size(), kWfmOps); ++k) {
			if (ops->items()[k].is_map()) {
				decode_op(ops->items()[k], sound.ops[k]);
			}
		}
	}
	if (const serialization::Value* phase = value.find("phase");
	    phase != nullptr && !decode_mask(*phase, sound.phase_cells)) {
		return false;
	}
	if (const serialization::Value* position = value.find("position");
	    position != nullptr && !decode_mask(*position, sound.position_cells)) {
		return false;
	}
	decode_tone(value, sound.tone);
	return true;
}

// The resonator row: its exciter and resonator kinds and the tone.

namespace {

using audio::pool::ExciterKind;
using audio::pool::ResonatorKind;

/// The words a state writes for each kind, in the enum's order.
constexpr std::array<std::string_view, 4> kExciterWords{"noise", "mallet", "grains", "bow"};
constexpr std::array<std::string_view, 4> kResonatorWords{"string", "modal", "bowed", "body"};
static_assert(std::to_underlying(ExciterKind::Bow) + 1 == kExciterWords.size());
static_assert(std::to_underlying(ResonatorKind::Body) + 1 == kResonatorWords.size());
/// The kind @p words names at @p key of @p map: nullopt for a missing key (kept), false through @p ok for an unknown
/// word.
template <class E, std::size_t N>
[[nodiscard]] std::optional<E> read_kind(const serialization::Value& map, std::string_view key,
                                         const std::array<std::string_view, N>& words, bool& ok) {
	const serialization::Value* node = map.find(key);
	if (node == nullptr) {
		return std::nullopt;
	}
	const std::string* text = serialization::text_of(node);
	for (std::size_t i = 0; text != nullptr && i < N; ++i) {
		if (*text == words[i]) {
			return static_cast<E>(i);
		}
	}
	ok = false;
	return std::nullopt;
}

} // namespace

serialization::Value RowCodec<audio::rows::ResonatorRow>::encode(const audio::rows::ResonatorRow::Sound& sound) {
	auto out = serialization::Value::make_map();
	out.set("exciter", serialization::Value::make_text(std::string{kExciterWords[std::to_underlying(sound.exciter)]}));
	out.set("resonator",
	        serialization::Value::make_text(std::string{kResonatorWords[std::to_underlying(sound.resonator)]}));
	encode_tone(sound.tone, out);
	return out;
}

bool RowCodec<audio::rows::ResonatorRow>::decode(const serialization::Value& value,
                                                 audio::rows::ResonatorRow::Sound& sound) {
	if (!value.is_map()) {
		return false;
	}
	bool ok = true;
	const auto exciter = read_kind<ExciterKind>(value, "exciter", kExciterWords, ok);
	const auto resonator = read_kind<ResonatorKind>(value, "resonator", kResonatorWords, ok);
	if (!ok) {
		return false;
	}
	sound.exciter = exciter.value_or(sound.exciter);
	sound.resonator = resonator.value_or(sound.resonator);
	decode_tone(value, sound.tone);
	return true;
}

} // namespace deluge::instruments::modern::codec
