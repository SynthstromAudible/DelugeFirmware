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

/// @file
/// @brief Classic's envelope off its fast path: the other modes' programs and blocks, the clip's, and the events.
module deluge.instruments.classic.audio.modulation;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.envelope;
import deluge.instruments.classic.state;

namespace deluge::instruments::classic::audio::modulation {
namespace {

using dsp::Q;
using dsp::UQ;
using dsp::fixed::StageChange;

/// AHD's hold runs this much faster than a decay at the same param.
constexpr uint32_t kAhdHoldSpeedup = 8;

/// The product of two levels, rounded half up: one is never negative, so it never wraps.
[[nodiscard]] Q<31> product(Q<31> a, Q<31> b) {
	return narrow_round_wrap<Q<31>>(mul_wide(a, b));
}

/// AR's and MPE's program: the stages before Sustain pass to it, and Sustain follows the sustain level raised by
/// @p input's share of the headroom (an input below 0 pulls it down, to 0 at least).
[[nodiscard]] ClassicProgram classic_follow(const EnvelopeParams& p, UQ<23> fast_rate, state::EnvelopeMode mode,
                                            Q<31> input) {
	ClassicProgram program = classic_adsr(p, fast_rate);
	program.mode = mode;
	program.follow_target = std::max(add_sat(p.sustain, product(sub_wrap(Q<31>::max(), p.sustain), input)), Q<31>{});
	return program;
}

[[nodiscard]] constexpr bool follows(state::EnvelopeMode mode) {
	return mode == state::EnvelopeMode::Ar || mode == state::EnvelopeMode::Mpe;
}

} // namespace

ClassicProgram classic_ahd(const EnvelopeParams& p, UQ<23> fast_rate) {
	ClassicProgram program = classic_adsr(p, fast_rate);
	program.mode = state::EnvelopeMode::Ahd;
	// Raw: the decay's word sped up, at most a stage a sample
	constexpr uint32_t kEnd = dsp::fixed::kEnvelopeStageEnd;
	program.hold = UQ<23>::from_raw(p.decay.raw() >= kEnd / kAhdHoldSpeedup ? kEnd : p.decay.raw() * kAhdHoldSpeedup);
	program.live_level = Q<31>{};
	return program;
}

ClassicProgram classic_ar(const EnvelopeParams& p, UQ<23> fast_rate) {
	return classic_follow(p, fast_rate, state::EnvelopeMode::Ar, Q<31>{});
}

ClassicProgram classic_mpe(const EnvelopeParams& p, UQ<23> fast_rate) {
	return classic_follow(p, fast_rate, state::EnvelopeMode::Mpe, p.follow_input);
}

ClassicProgram classic_clip(const ClipEnvelopeParams& p, UQ<23> fast_rate) {
	return {.attack = p.attack,
	        .decay = p.decay,
	        .release = p.release,
	        .fast = fast_rate,
	        .live_level = p.sustain,
	        .eighths = state::kAudioClipEighths,
	        .mode = state::EnvelopeMode::Adsr};
}

dsp::fixed::Program to_program(const ClassicProgram& p) {
	dsp::fixed::Program program{.live_level = p.live()};
	for (uint8_t i = 0; i <= std::to_underlying(EnvelopeStage::FastRelease); ++i) {
		program.segments[i] = p.segment(i);
	}
	return program;
}

EnvelopeOutput Envelope::render_mode(uint32_t samples, const EnvelopeParams& p) {
	StageChange released = StageChange::No;
	if (follows(mode) && stage() < EnvelopeStage::Release && key_up_waiting) {
		released = release(); // its key went up under a mode that had no release
	}
	if (stage() == EnvelopeStage::FastRelease) {
		fast_rate = std::max(fast_rate, doubled(p.release));
	}
	EnvelopeOutput out{};
	switch (mode) {
	case state::EnvelopeMode::Ahd:
		out = finish(run.advance(classic_ahd(p, fast_rate), samples));
		break;
	case state::EnvelopeMode::Ar:
		out = finish(run.advance(classic_ar(p, fast_rate), samples));
		break;
	default:
		out = finish(run.advance(classic_mpe(p, fast_rate), samples));
		break;
	}
	out.change |= released;
	return out;
}

EnvelopeOutput Envelope::render_clip(uint32_t samples, const ClipEnvelopeParams& p) {
	if (stage() == EnvelopeStage::FastRelease) {
		fast_rate = std::max(fast_rate, doubled(p.release));
	}
	return finish(run.advance(classic_clip(p, fast_rate), samples));
}

EnvelopeOutput Envelope::start(const EnvelopeStart& s) {
	mode = s.shape.mode;
	curve = s.shape.curve;
	key_up_waiting = false;
	const bool ahd = mode == state::EnvelopeMode::Ahd;
	const Q<31> smoothed = ahd ? Q<31>{} : s.sustain;
	// The followers reach their target on the first render even without an attack, whose rate is then huge
	const StageChange change =
	    s.attack == AttackStart::Attack || follows(mode)
	        ? run.start(std::to_underlying(EnvelopeStage::Attack), Q<31>{}, smoothed)
	        : run.start(std::to_underlying(ahd ? EnvelopeStage::Hold : EnvelopeStage::Decay), Q<31>::max(), smoothed);
	return {.level = detail::centred(run.level), .change = change};
}

StageChange Envelope::key_up(HasSustain has_sustain) {
	bool releases = has_sustain == HasSustain::Yes;
	if (mode == state::EnvelopeMode::Ahd) {
		releases = false; // a one-shot
	}
	else if (mode != state::EnvelopeMode::Adsr) {
		releases = true; // held while the note is
	}
	if (!releases) {
		key_up_waiting = true;
		return StageChange::No;
	}
	return stage() < EnvelopeStage::Release ? release() : StageChange::No;
}

StageChange Envelope::release(ReleaseFrom from) {
	if (from == ReleaseFrom::FullIfUnstarted && stage() == EnvelopeStage::Attack && run.position.position == 0) {
		run.level = Q<31>::max();
	}
	fast_rate = kSoftCullRate;
	return run.enter(std::to_underlying(EnvelopeStage::Release));
}

StageChange Envelope::fast_release(UQ<23> rate) {
	fast_rate = rate;
	return run.enter(std::to_underlying(EnvelopeStage::FastRelease));
}

void Envelope::resume_attack(Q<31> level) {
	const EnvelopeParams params{.shape = {.mode = mode, .curve = curve}};
	run.resume(follows(mode) ? classic_ar(params, fast_rate) : classic_adsr(params, fast_rate), level);
}

} // namespace deluge::instruments::classic::audio::modulation
