/*
 * Copyright © 2014-2023 Synthstrom Audible Limited, 2026 Synthstrom Audible Limited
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

module deluge.instruments.classic.audio.sources;

import std.compat;
import deluge.base.contract;
import deluge.dsp.core;
import deluge.dsp.fixed.noise;
import deluge.dsp.fixed.pitch_shift;
import deluge.dsp.fixed.sample_read;
import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.ports;
import deluge.synth.source;

namespace deluge::instruments::classic::audio::sources {

namespace {
using detail::InputPlay;
using dsp::ChannelSelect;
using dsp::Q;
using dsp::StereoSample;
using dsp::fixed::pitch_shift::InputRing;
using dsp::fixed::sample_read::Increment;

/// The increment that plays the input at its natural rate, 1.0 in UQ8.24.
constexpr Increment kNaturalRate = Increment::one();

/// @brief The voice's buffer layout this block.
enum class Layout : uint8_t {
	Mono,   ///< one word a frame
	Stereo, ///< interleaved frames
	Panned, ///< interleaved frames, a stereo-unison part panned across them
};

/// @brief The layout of @p block's buffer.
constexpr Layout layout_of(const backend::SourceBlock& block) {
	if (block.stereo_unison) {
		return Layout::Panned;
	}
	return block.stereo_buffer ? Layout::Stereo : Layout::Mono;
}

/// @brief A unison part's pans, Q1.30 (2^30 unity).
struct Pans {
	Q<30> l;
	Q<30> r;
};

/// @brief The input sample at @p word of the ring.
[[gnu::always_inline]] inline Q<31> sample_at(const int32_t* word) {
	// Raw: the codec's words are Q31 samples
	return Q<31>::from_raw(*word);
}

/// @brief An input sample times @p amplitude (Q31): the high word of the product (×2), then ×8: the input is levelled
/// ×16 into the voice.
[[gnu::always_inline]] inline Q<31> levelled(Q<31> sample, Q<31> amplitude) {
	return scale_shl_wrap<3>(mul_as_wrap<Q<31>>(sample, amplitude));
}

/// @brief The word the shifter steps for @p increment (UQ8.24).
constexpr int32_t shifter_word(Increment increment) {
	// Raw: the shifter steps UQ8.24 words
	return static_cast<int32_t>(increment.raw());
}

/// @brief Adds a mono frame @p m into frame @p i of @p out in layout @p L.
template <Layout L>
[[gnu::always_inline]] inline void add_mono(std::span<Q<31>> out, size_t i, Q<31> m, Pans pans) {
	if constexpr (L == Layout::Mono) {
		backend::add_into(&out[i], m);
	}
	else if constexpr (L == Layout::Stereo) {
		backend::add_frame(&out[2 * i], StereoSample{.l = m, .r = m});
	}
	else {
		backend::add_panned(&out[2 * i], m, pans.l, pans.r);
	}
}

/// @brief Adds a stereo frame (@p l, @p r) into frame @p i of @p out in layout @p L; a mono buffer takes their mean.
template <Layout L>
[[gnu::always_inline]] inline void add_stereo(std::span<Q<31>> out, size_t i, Q<31> l, Q<31> r, Pans pans) {
	if constexpr (L == Layout::Mono) {
		backend::add_into(&out[i], add_wrap(halve_floor(l), halve_floor(r)));
	}
	else if constexpr (L == Layout::Stereo) {
		backend::add_frame(&out[2 * i], StereoSample{.l = l, .r = r});
	}
	else {
		backend::add_panned(&out[2 * i], l, r, pans.l, pans.r);
	}
}

/// @brief Adds frames of the input from its ring at its natural rate, in layout @p L, both sides of each frame when
/// @p Stereo.
template <Layout L, bool Stereo>
struct AddNatural {
	/// @param channel The ring word a mono read takes (0 left, 1 right); unused when @p Stereo.
	/// @param amplitude The source amplitude (Q31), stepped by @p step (Q31) before each frame.
	static void run(std::span<Q<31>> out, size_t frames, const InputRing& ring, size_t channel, Q<31> amplitude,
	                Q<31> step, Pans pans) {
		const int32_t* __restrict__ pos = ring.read_pos;
		for (size_t i = 0; i < frames; i++) {
			amplitude = add_wrap(amplitude, step);
			if constexpr (Stereo && L == Layout::Mono) {
				// Condensed before levelling: the mean of the sides
				const Q<31> mean = add_wrap(halve_floor(sample_at(&pos[0])), halve_floor(sample_at(&pos[1])));
				backend::add_into(&out[i], levelled(mean, amplitude));
			}
			else if constexpr (Stereo) {
				add_stereo<L>(out, i, levelled(sample_at(&pos[0]), amplitude), levelled(sample_at(&pos[1]), amplitude),
				              pans);
			}
			else {
				add_mono<L>(out, i, levelled(sample_at(&pos[channel]), amplitude), pans);
			}
			pos = ring.after(pos);
		}
	}
};

/// @brief Adds a shifter's rendered block (mono, or interleaved when @p Stereo) into a buffer in layout @p L.
template <Layout L, bool Stereo>
struct FoldShifted {
	static void run(std::span<Q<31>> out, size_t frames, std::span<const Q<31>> rendered, Pans pans) {
		for (size_t i = 0; i < frames; i++) {
			if constexpr (Stereo) {
				add_stereo<L>(out, i, rendered[2 * i], rendered[(2 * i) + 1], pans);
			}
			else {
				add_mono<L>(out, i, rendered[i], pans);
			}
		}
	}
};

/// @brief Runs @p Loop for @p layout and @p stereo, chosen once a block, so its frame loop branches on neither.
template <template <Layout, bool> class Loop, class... Args>
void run_for(Layout layout, bool stereo, const Args&... args) {
	switch (layout) {
	case Layout::Mono:
		if (stereo) {
			Loop<Layout::Mono, true>::run(args...);
		}
		else {
			Loop<Layout::Mono, false>::run(args...);
		}
		break;
	case Layout::Stereo:
		if (stereo) {
			Loop<Layout::Stereo, true>::run(args...);
		}
		else {
			Loop<Layout::Stereo, false>::run(args...);
		}
		break;
	case Layout::Panned:
		if (stereo) {
			Loop<Layout::Panned, true>::run(args...);
		}
		else {
			Loop<Layout::Panned, false>::run(args...);
		}
		break;
	}
}
} // namespace

InputPlay InputSource::prepare(Increment increment) {
	if (increment == kNaturalRate) {
		if (shifter_.exists() && shifter_.may_be_removed_without_click()) {
			shifter_.destroy();
		}
		return shifter_.exists() ? InputPlay::Shifting : InputPlay::Natural;
	}
	if (shifter_.exists()) {
		return InputPlay::Shifting;
	}
	// Both sides fold to the left when the host has no stereo input
	const ChannelSelect channels =
	    channels_ == ChannelSelect::Both && !in_->stereo_input_available() ? ChannelSelect::Left : channels_;
	// The shifter reads the oscillator's history of the channel's frame; a history the memory refused is absent
	const bool have_history =
	    live_inputs_ != nullptr
	    && (channels == ChannelSelect::Both ? live_inputs_->stereo != nullptr : live_inputs_->mono != nullptr);
	if (!have_history) {
		return InputPlay::Silent;
	}
	// A pool with no block free leaves the slot silent this block, to try again next block
	if (!shifter_.create(channels, shifter_word(increment), *live_inputs_)) {
		in_->report_shifter_refusal();
		return InputPlay::Silent;
	}
	return InputPlay::Shifting;
}

synth::SourceRenderResult InputSource::render(const backend::SourceBlock& block) {
	// Raw: the block's increment word is the input's increment, UQ8.24
	const Increment increment = Increment::from_raw(block.phase_increment.raw());
	const InputPlay play = prepare(increment);
	if (play == InputPlay::Silent) {
		return synth::SourceRenderResult::Active;
	}

	const Layout layout = layout_of(block);
	const auto frames = static_cast<size_t>(block.num_samples);
	const std::span<Q<31>> out{block.osc_buffer, layout == Layout::Mono ? frames : 2 * frames};
	const Pans pans{.l = block.amplitude_l, .r = block.amplitude_r};
	const InputRing ring = ports::ring_of(*in_);

	if (play == InputPlay::Shifting) {
		const bool stereo = shifter_.stereo();
		// A shifter writes its own layout: straight into a buffer of that layout, else through the scratch
		const bool direct = stereo ? layout == Layout::Stereo : layout == Layout::Mono;
		std::span<Q<31>> target = out;
		if (!direct) {
			contract::audit(2 * frames <= block.stereo_scratch.size());
			target = block.stereo_scratch.first(stereo ? 2 * frames : frames);
			std::ranges::fill(target, Q<31>{});
		}
		// The shifter steps the increment's word and reports the hops it ended, for the host's CPU-load accounting
		in_->report_hops(shifter_.render(target.data(), block.num_samples, shifter_word(increment),
		                                 block.source_amplitude, block.amplitude_increment,
		                                 block.input.interpolation_buffer_size, ring, *live_inputs_, *block.noise));
		if (!direct) {
			run_for<FoldShifted>(layout, stereo, out, frames, std::span<const Q<31>>{target}, pans);
		}
		return synth::SourceRenderResult::Active;
	}

	// Both sides only while the host has a stereo input; the right alone reads the left of an internal mono mic
	const bool stereo_input = in_->stereo_input_available();
	const bool stereo = channels_ == ChannelSelect::Both && stereo_input;
	const size_t channel = channels_ == ChannelSelect::Right && stereo_input ? 1 : 0;
	run_for<AddNatural>(layout, stereo, out, frames, ring, channel, block.source_amplitude, block.amplitude_increment,
	                    pans);
	return synth::SourceRenderResult::Active;
}

void InputSource::unassign(bool /*deleting_song*/) {
	shifter_.destroy();
}

} // namespace deluge::instruments::classic::audio::sources
