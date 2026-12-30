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

#include "plugin/types/engine_drawing.h"

module deluge.instruments.modern.drawing;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fp.osc;
import deluge.dsp.fp.warp;
import deluge.dsp.fp.wavetable;
import deluge.dsp.vector;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;

namespace deluge::instruments::modern::drawing {

namespace {

namespace dfp = dsp::fp;
namespace warp = dsp::fp::warp;
using instruments::modern::audio::pool::Modulator;
using instruments::modern::audio::pool::WarpOscSound;

/// The band a drawing reads: 64 harmonics, more than 128 columns show.
constexpr std::size_t kBand = 4;

/// The angle's sine and cosine − 1, from degrees clamped as the oscillator clamps them (NaN reads 0).
struct Rotation {
	float sin = 0.f;
	float cos_minus_1 = 0.f;
};
Rotation rotation_of(float degrees) {
	const float d = std::isnan(degrees) ? 0.f : std::clamp(degrees, -90.f, 90.f);
	const float theta = d * std::numbers::pi_v<float> / 180.f;
	return {.sin = std::sin(theta), .cos_minus_1 = std::cos(theta) - 1.f};
}

/// @p o 's table read at phase @p p and frame @p y, scaled to about ±1; silence without a table.
float table_read(const WarpOscSound& o, uint32_t p, float y) {
	if (o.table == nullptr) {
		return 0.f;
	}
	const auto q15 = dfp::wavetable::read_view<float>(*o.table, kBand, p, std::clamp(y, 0.f, 1.f));
	return q15 * 0x1p-15f * o.table->gain[kBand];
}

/// @p o 's wave at phase @p p: its shape read as the oscillator reads it, a table at @p position (rotated on
/// WAVETABLE_2D).
float shape_read(const WarpOscSound& o, uint32_t p, float position, const Rotation& r) {
	const auto start = static_cast<uint32_t>(dfp::band_offset(kBand));
	const uint32_t bits = dfp::band_bits(kBand);
	switch (o.shape) {
	case warp::Shape::SAW:
		return dfp::read_band<float>(dfp::saw_bands(), start, bits, p);
	case warp::Shape::TRIANGLE:
		return dfp::read_band<float>(dfp::tri_bands(), start, bits, p);
	case warp::Shape::SINE: {
		// The saw set's last band is −(2/π)·sin
		constexpr std::size_t kSine = dfp::kSawBands - 1;
		return dfp::read_band<float>(dfp::saw_bands(), static_cast<uint32_t>(dfp::band_offset(kSine)),
		                             dfp::band_bits(kSine), p)
		       * (-std::numbers::pi_v<float> / 2.f);
	}
	case warp::Shape::PULSE: // the oscillator's default width, ½: the row has no param for it
		return dfp::read_band<float>(dfp::saw_bands(), start, bits, p)
		       - dfp::read_band<float>(dfp::saw_bands(), start, bits, p + 0x80000000U);
	case warp::Shape::WAVETABLE:
		return table_read(o, p, position);
	case warp::Shape::WAVETABLE_2D:
		return table_read(o, dfp::wavetable::rotated_x<float>(p, r.cos_minus_1),
		                  dfp::wavetable::rotated_y<float>(p, position, r.sin));
	}
	return 0.f;
}

/// A repeatable noise sample in [−1, 1) (xorshift32).
float next_noise(uint32_t& state) {
	state ^= state << 13U;
	state ^= state >> 17U;
	state ^= state << 5U;
	return (static_cast<float>(state) * 0x1p-31f) - 1.f;
}

/// What one cycle's render of one oscillator needs.
struct Cycle {
	const WarpOscSound* osc;
	const WarpOscSound* other;
	float other_ratio;                    ///< The other oscillator's pitch over this one's.
	std::array<warp::Mode, 2> mode;       ///< Each slot's mode; OFF for the dry cycle.
	std::array<Modulator, 2> modulator;   ///< Each slot's signal.
	std::array<warp::SlotValues, 2> slot; ///< Each slot's coefficients.
	std::array<float, 2> depth;           ///< Each slot's depth, 0..1, for SCAN.
	std::array<float, 2> wet;             ///< Each slot's dry/wet, 0..1.
	float position;
	Rotation rotation;
};

/// One cycle's render: the phasor warps, then the read warps, the read, and the output warps, slot by slot, as the
/// oscillator orders them, one note cycle long.
class Render {
public:
	Render(const Cycle& c, std::size_t n)
	    : c_{&c}, inc_{static_cast<uint32_t>(0x1p32 / static_cast<double>(n))},
	      other_inc_{static_cast<uint32_t>(
	          std::min(0x1p32 * static_cast<double>(c.other_ratio) / static_cast<double>(n), 0x1p31))} {}

	/// The cycle into @p out.
	void operator()(std::span<float> out) {
		for (std::size_t i = 0; i < out.size(); ++i) {
			dry_phase_ = static_cast<uint32_t>(i) * inc_;
			other_signal_ = shape_read(*c_->other, master_, c_->position, c_->rotation);
			noise_signal_ = next_noise(noise_);
			out[i] = output_warps(sample());
			before_ = last_;
			last_ = out[i];
			step();
		}
	}

private:
	/// Slot @p s 's modulator this sample.
	[[nodiscard]] float signal(std::size_t s) const {
		switch (c_->modulator[s]) {
		case Modulator::OtherOsc:
			return other_signal_;
		case Modulator::Self:
			return (last_ + before_) * 0.5f;
		case Modulator::Noise:
			return noise_signal_;
		case Modulator::Sine:
			return std::sin(2.f * std::numbers::pi_v<float> * dsp::to_unit(dry_phase_));
		}
		return 0.f;
	}

	/// @p p through the read warps, each at its wet.
	[[nodiscard]] uint32_t read_warps(uint32_t p) const {
		for (std::size_t s = 0; s < 2; ++s) {
			const warp::SlotValues& k = c_->slot[s];
			uint32_t w = 0;
			switch (c_->mode[s]) {
			case warp::Mode::FM_PHASE:
				w = warp::pm(p, signal(s), k.depth);
				break;
			case warp::Mode::PW_SQUEEZE:
				w = warp::pw_squeeze(p, k.a, k.b);
				break;
			case warp::Mode::PW_ASYM:
				w = warp::pw_asym(p, k.a, k.b, k.c);
				break;
			case warp::Mode::PW_HARMONIC:
				w = warp::pw_harmonic(p, k.k_whole, k.a);
				break;
			default:
				continue;
			}
			p = c_->wet[s] < 1.f ? warp::toward(p, w, c_->wet[s]) : w;
		}
		return p;
	}

	/// The frame a flat table reads at: SCAN moves it by signal · depth · ½ · wet.
	[[nodiscard]] float scanned_position() const {
		float position = c_->position;
		for (std::size_t s = 0; s < 2; ++s) {
			if (c_->mode[s] == warp::Mode::SCAN) {
				position += signal(s) * c_->depth[s] * 0.5f * c_->wet[s];
			}
		}
		return std::clamp(position, 0.f, 1.f);
	}

	/// This sample's read: at the phasor warps' phase, blended by their wet against the dry phasor's read.
	[[nodiscard]] float sample() {
		uint32_t read = phase_;
		float phasor_wet = -1.f; // none
		step_ = inc_;
		for (std::size_t s = 0; s < 2; ++s) {
			if (c_->mode[s] == warp::Mode::FM_LINEAR) {
				step_ = warp::fm_linear(step_, signal(s), c_->slot[s].depth);
			}
			if (c_->mode[s] == warp::Mode::SYNC_RATIO) {
				read = ratio_phase_;
			}
			if (warp::is_phasor_warp(c_->mode[s]) && c_->mode[s] != warp::Mode::SUPER) {
				phasor_wet = c_->wet[s];
			}
		}
		const float position = scanned_position();
		const float x = shape_read(*c_->osc, read_warps(read), position, c_->rotation);
		if (phasor_wet < 0.f) {
			return x;
		}
		const float d = shape_read(*c_->osc, read_warps(dry_phase_), position, c_->rotation);
		return d + ((x - d) * phasor_wet);
	}

	/// @p x through the output warps, each at its wet.
	[[nodiscard]] float output_warps(float x) const {
		for (std::size_t s = 0; s < 2; ++s) {
			const warp::SlotValues& k = c_->slot[s];
			float w = 0.f;
			switch (c_->mode[s]) {
			case warp::Mode::RING:
				w = warp::ring(x, signal(s));
				break;
			case warp::Mode::AM:
				w = warp::am(x, signal(s), k.depth);
				break;
			case warp::Mode::FOLD:
				w = warp::fold(x, k.depth);
				break;
			case warp::Mode::DRIVE:
				w = warp::drive(x, k.depth);
				break;
			default:
				continue;
			}
			x = warp::mix(x, w, c_->wet[s]);
		}
		return x;
	}

	/// Steps the phasors: SYNC_HARD resets on the master's wrap, SYNC_RATIO's read phasor on the pitch's.
	void step() {
		const uint32_t was = phase_;
		phase_ += step_;
		const uint32_t master_was = master_;
		master_ += other_inc_;
		if (c_->mode[0] == warp::Mode::SYNC_HARD || c_->mode[1] == warp::Mode::SYNC_HARD) {
			phase_ = warp::sync_reset(phase_, warp::wrapped(master_was, master_));
		}
		ratio_phase_ += c_->slot[0].ratio_inc + c_->slot[1].ratio_inc;
		ratio_phase_ = warp::sync_reset(ratio_phase_, warp::wrapped(was, phase_));
	}

	const Cycle* c_;
	uint32_t inc_;
	uint32_t other_inc_;
	uint32_t step_ = 0;
	uint32_t phase_ = 0;       ///< The warped phasor.
	uint32_t dry_phase_ = 0;   ///< The plain phasor.
	uint32_t ratio_phase_ = 0; ///< SYNC_RATIO's read phasor.
	uint32_t master_ = 0;      ///< SYNC_HARD's master: the other oscillator's phasor.
	uint32_t noise_ = 0x9e3779b9U;
	float other_signal_ = 0.f;
	float noise_signal_ = 0.f;
	float last_ = 0.f;
	float before_ = 0.f;
};

void render(const Cycle& c, std::span<float> out) {
	Render{c, out.size()}(out);
}

/// A value by id, NaN and missing as @p otherwise.
float value_at(std::span<const float> values, modern::audio::rows::WarpParam p, float otherwise) {
	const auto id = std::size_t{std::to_underlying(p)};
	return id < values.size() && !std::isnan(values[id]) ? values[id] : otherwise;
}

} // namespace

void warp_cycles(const modern::audio::rows::WarpRow::Sound& sound, std::span<const float> values, uint8_t osc,
                 std::span<float> live, std::span<float> dry, float position, float angle_degrees) {
	const std::size_t k = std::min<std::size_t>(osc, 1);
	const float transpose =
	    std::clamp(value_at(values, modern::audio::rows::WarpParam::Osc2Transpose, 0.f), -48.f, 48.f);
	const float ratio = std::exp2(transpose / 12.f);
	Cycle c{.osc = &sound.osc[k],
	        .other = &sound.osc[1 - k],
	        .other_ratio = k == 0 ? ratio : 1.f / ratio,
	        .mode = {},
	        .modulator = {},
	        .slot = {},
	        .depth = {},
	        .wet = {},
	        .position = std::isnan(position) ? 0.f : std::clamp(position, 0.f, 1.f),
	        .rotation = rotation_of(angle_degrees)};
	const float render_frequency = 1.f / static_cast<float>(live.size());
	for (std::size_t s = 0; s < 2; ++s) {
		const auto i = static_cast<uint32_t>((2 * k) + s);
		const auto slot_param = [&](modern::audio::rows::WarpParam first) {
			return static_cast<modern::audio::rows::WarpParam>(std::to_underlying(first) + i);
		};
		const float depth =
		    std::clamp(value_at(values, slot_param(modern::audio::rows::WarpParam::Slot1aDepth), 0.f), 0.f, 1.f);
		const float wet =
		    std::clamp(value_at(values, slot_param(modern::audio::rows::WarpParam::Slot1aWet), 1.f), 0.f, 1.f);
		c.mode[s] = sound.osc[k].slots[s].mode;
		c.modulator[s] = sound.osc[k].slots[s].modulator;
		c.slot[s] = warp::slot_values(c.mode[s], warp::SlotSettings{.depth = depth, .ratio = 1.f, .wet = wet},
		                              render_frequency);
		c.depth[s] = depth;
		c.wet[s] = wet;
	}
	render(c, live);
	Cycle off = c;
	off.mode = {warp::Mode::OFF, warp::Mode::OFF};
	off.slot = {};
	render(off, dry.first(std::min(dry.size(), live.size())));
	// One scale for both, so a warp that only grows the cycle still shows as grown
	float peak = 1.f;
	for (const float x : live) {
		peak = std::max(peak, std::abs(x));
	}
	for (const float x : dry) {
		peak = std::max(peak, std::abs(x));
	}
#pragma clang loop vectorize(disable) interleave(disable) // a drawing's cycle, once a redraw: nothing to gain
	for (float& x : live) {
		x /= peak;
	}
#pragma clang loop vectorize(disable) interleave(disable) // a drawing's cycle, once a redraw: nothing to gain
	for (float& x : dry) {
		x /= peak;
	}
}

void warp_table_read(const modern::audio::rows::WarpRow::Sound& sound, uint8_t osc, float position, float angle_degrees,
                     std::span<TablePoint> out) {
	const WarpOscSound& o = sound.osc[std::min<std::size_t>(osc, 1)];
	const float y = std::isnan(position) ? 0.f : std::clamp(position, 0.f, 1.f);
	const bool rotating = o.shape == warp::Shape::WAVETABLE_2D;
	const Rotation r = rotating ? rotation_of(angle_degrees) : Rotation{};
	const std::size_t n = out.size();
	for (std::size_t i = 0; i < n; ++i) {
		// Phase from 0 to the cycle's last step: the last point stands at the cycle's end, not back at its start
		const double t = n > 1 ? static_cast<double>(i) / static_cast<double>(n - 1) : 0.;
		const auto p = static_cast<uint32_t>(std::min(t * 0x1p32, 0x1p32 - 1.));
		const uint32_t x = rotating ? dfp::wavetable::rotated_x<float>(p, r.cos_minus_1) : p;
		const float frame = rotating ? dfp::wavetable::rotated_y<float>(p, y, r.sin) : y;
		out[i] = {.x = dsp::to_unit(x),
		          .frame = frame,
		          .value =
		              o.shape == warp::Shape::WAVETABLE || rotating ? table_read(o, x, frame) : shape_read(o, p, y, r)};
	}
}

plugin::DrawingKind warp_overview() {
	return plugin::DrawingKind::CyclePair;
}

plugin::DrawingKind warp_drawing_for(uint32_t param_id) {
	const bool slot = param_id >= std::to_underlying(modern::audio::rows::WarpParam::Slot1aDepth)
	                  && param_id <= std::to_underlying(modern::audio::rows::WarpParam::Slot2bWet);
	return slot ? plugin::DrawingKind::TurnedCycle : plugin::DrawingKind::None;
}

} // namespace deluge::instruments::modern::drawing
