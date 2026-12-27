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

// The workloads the chain runtimes run against their reference (reference_chains.h): per home, blocks of 1 to 9 and
// 128 frames, in stereo and in mono, sounding and silent, each mod FX path, the delay off and ringing, the compressor
// on and reset, the stutter off and playing, and the sidechain ducking on hits; and what the test needs to build two
// chains alike (allocators, a delay arena over test memory, the settings and hand-overs an owner makes).

#pragma once

#include "effects/bitcrush.h"
#include "effects/chain_core.h"
#include "effects/delay.h"
#include "effects/delay_arena.h"
#include "effects/filter.h"
#include "effects/state.h"
#include "effects/stutter.h"
#include "effects/words.h"
#include "plugin/types/sync.h"
#include "support/memory/hook_memory.h"
#include "util/synth_noise.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <new>
#include <string_view>
#include <utility>
#include <vector>
import deluge.dsp.core;

namespace chain_workloads {

using deluge::dsp::StereoSample;
namespace fx = deluge::effects;

// ---- Memory ---------------------------------------------------------------------------------------------------------

inline void* ring_allocate(std::size_t bytes) {
	return ::operator new(bytes, std::align_val_t{16}, std::nothrow);
}
inline void ring_release(void* block) {
	::operator delete(block, std::align_val_t{16});
}
/// The mod FX's, the granular's and the stutter's blocks: the general heap, through a memory service.
inline deluge::test::HookMemory& memory() {
	static deluge::test::HookMemory hooks{ring_allocate, ring_release};
	return hooks;
}

/// A first-fit heap over one lent region, as the arena's regions are.
struct Heap {
	std::byte* base = nullptr;
	std::size_t size = 0;
	std::vector<std::pair<std::size_t, std::size_t>> blocks; ///< (offset, size), sorted by offset

	void* alloc(std::size_t bytes) {
		const std::size_t need = (bytes + 15) & ~std::size_t{15};
		std::size_t at = 0;
		for (auto next = blocks.begin();; ++next) {
			const std::size_t end = next == blocks.end() ? size : next->first;
			if (end >= at && end - at >= need) {
				blocks.insert(next, {at, need});
				return base + at;
			}
			if (next == blocks.end()) {
				return nullptr;
			}
			at = next->first + next->second;
		}
	}
	void free(void* block) {
		const auto offset = static_cast<std::size_t>(static_cast<std::byte*>(block) - base);
		std::erase_if(blocks, [&](const auto& b) { return b.first == offset; });
	}
};

inline std::vector<std::unique_ptr<Heap>>& heaps() {
	static std::vector<std::unique_ptr<Heap>> all;
	return all;
}
inline void* lend(std::size_t bytes) {
	return ::operator new(bytes, std::align_val_t{16});
}
inline void unlend(void* region) {
	::operator delete(region, std::align_val_t{16});
}
inline void* create_heap(void* base, std::size_t bytes) {
	heaps().push_back(std::make_unique<Heap>(Heap{static_cast<std::byte*>(base), bytes, {}}));
	return heaps().back().get();
}
inline void* heap_alloc(void* heap, std::size_t bytes) {
	return static_cast<Heap*>(heap)->alloc(bytes);
}
inline void heap_free(void* heap, void* block) {
	static_cast<Heap*>(heap)->free(block);
}
inline void request_maintenance() {
}
inline constexpr fx::DelayArenaMemory kArenaMemory{lend,       unlend,    create_heap,
                                                   heap_alloc, heap_free, request_maintenance};

// ---- Workloads ------------------------------------------------------------------------------------------------------

/// One workload: the settings and the per-block conditions both sides run.
struct Workload {
	std::string_view name;
	fx::ModFxType mod_fx; ///< The owner's type.
	bool knob_off;        ///< A host chain's soft off: the type in effect is NONE while the setting is not.
	bool stereo;
	bool silent;       ///< Silence comes in (a track chain's content did not render; a sound has no voices).
	bool delay;        ///< A digital delay with its feedback up.
	int32_t threshold; ///< The compressor threshold param: 0 resets it.
	bool stutter;      ///< The owner is the one stuttering, from the first block.
	bool sidechain;    ///< A track chain's sidechain is on, hit every seventh block.
	bool post;         ///< The master's post-reverb half renders (false: a stem export without song FX).
};

inline constexpr std::array kWorkloads{
    Workload{"plain", fx::ModFxType::None, false, true, false, false, 0, false, false, true},
    Workload{"chorus", fx::ModFxType::Chorus, false, true, false, false, 0, false, false, true},
    Workload{"phaser_mono", fx::ModFxType::Phaser, false, false, false, false, 0, false, false, true},
    Workload{"grain", fx::ModFxType::Grain, false, true, false, false, 0, false, false, true},
    Workload{"grain_off", fx::ModFxType::Grain, true, true, false, false, 0, false, false, true},
    Workload{"chorus_off", fx::ModFxType::Chorus, true, false, false, false, 0, false, false, true},
    Workload{"delay", fx::ModFxType::None, false, true, false, true, 0, false, false, true},
    Workload{"compressor", fx::ModFxType::None, false, true, false, false, 0x40000000, false, false, true},
    Workload{"compressor_off", fx::ModFxType::Chorus, false, true, false, true, 0, false, false, true},
    Workload{"silence", fx::ModFxType::Chorus, false, true, true, true, 0x40000000, false, true, true},
    Workload{"stutter", fx::ModFxType::None, false, true, false, true, 0, true, false, true},
    Workload{"sidechain", fx::ModFxType::None, false, false, false, false, 0x40000000, false, true, true},
    Workload{"no_post", fx::ModFxType::Chorus, false, true, false, true, 0x40000000, true, false, false},
};

/// The block lengths each workload runs, in order: 1 to 9 frames, then full blocks.
inline constexpr std::array<std::size_t, 16> kBlockFrames{1, 2, 3, 4, 5, 6, 7, 8, 9, 128, 128, 128, 64, 128, 32, 128};
inline constexpr int kBlocks = 96;
inline constexpr std::size_t kMaxFrames = 128;

/// @return The settings an owner holds for @p w.
inline fx::EffectStates settings(const Workload& w) {
	fx::EffectStates s;
	s.filter = {.lpf_mode = fx::LpfMode::Transistor24dB,
	            .hpf_mode = fx::HpfMode::HpLadder,
	            .route = fx::FilterRoute::HighToLow};
	s.saturation.clipping_amount = 3;
	s.mod_fx.type = w.mod_fx;
	s.delay = {.ping_pong = true,
	           .type = w.delay ? fx::DelayType::Digital : fx::DelayType::Off,
	           .sync_type = deluge::plugin::SyncType::Even,
	           .sync_level = deluge::plugin::SyncLevel::None};
	s.stutter = {.use_song_stutter = false, .quantized = false, .reversed = false, .ping_pong = false};
	s.compressor = {.attack = deluge::dsp::Q<31>::from_raw(10 << 24),
	                .release = deluge::dsp::Q<31>::from_raw(20 << 24),
	                .threshold = deluge::dsp::Q<31>::from_raw(0x30000000),
	                .ratio = deluge::dsp::Q<31>::from_raw(64 << 24),
	                .sidechain_hpf = deluge::dsp::Q<31>::from_raw(0),
	                .blend = deluge::dsp::Q<31>::from_raw(0x7FFFFFFF)};
	s.sidechain = {.attack = 327244,
	               .release = 992,
	               .sync_type = deluge::plugin::SyncType::Even,
	               .sync_level = deluge::plugin::SyncLevel::None};
	return s;
}

/// The hand-overs an owner makes when its settings take effect: the mod FX's and granular's type, the delay's.
inline void hand_over(fx::ChainCore& core, const fx::EffectStates& s) {
	fx::CoreChange change = core.prepare(s);
	core.commit(s, change);
	core.finish(change);
}

/// @brief Gives the delay's tapes back as an owner's teardown does.
inline void release(fx::ChainCore& core) {
	fx::DelayChange off = core.delay().prepare(fx::DelayType::Off);
	core.delay().commit(fx::DelayType::Off, off);
	core.delay().finish(off);
}

/// A stutter begun as its song begins it for an owner, at a rate whose tape (about 1,024 frames) fills and plays back
/// within the workload.
inline constexpr uint32_t kStutterRate = 16777216 * 16;
inline void begin(fx::Stutter& stutter, const fx::EffectStates& s) {
	fx::StutterChange change = stutter.prepare(kStutterRate);
	std::ignore = stutter.commit(change, s.stutter);
	stutter.finish(change);
}

/// @return The block's input: a deterministic signal, or silence.
inline std::vector<StereoSample> input(const Workload& w, int block, std::size_t frames) {
	std::vector<StereoSample> out(frames);
	if (w.silent && block >= 4) {
		return out;
	}
	uint32_t state = 0x1234567u + static_cast<uint32_t>(block) * 7919u;
	for (StereoSample& s : out) {
		state = state * 1103515245u + 12345u;
		const auto noise = static_cast<int32_t>(state >> 4) - (1 << 27);
		s.l = deluge::dsp::Q<31>::from_raw(noise);
		s.r = deluge::dsp::Q<31>::from_raw((noise >> 1) + static_cast<int32_t>(block << 20));
	}
	return out;
}

/// @return Whether sound comes in on @p block.
inline bool sounding(const Workload& w, int block) {
	return !(w.silent && block >= 4);
}

/// @return The mod FX, EQ and delay inputs both sides read on @p block (the delay's working state is set up by the
/// caller, on each side's delay).
inline fx::FxInputs fx_inputs(const Workload& w, const fx::EffectStates& s) {
	return fx::FxInputs{
	    .settings = &s,
	    .mod_fx_type = w.knob_off ? fx::ModFxType::None : w.mod_fx,
	    .mod_fx_rate = deluge::dsp::UQ<32>::from_raw(0x00800000),
	    .mod_fx_depth = deluge::dsp::q<31>(0.25),
	    .mod_fx_offset = deluge::dsp::q<31>(0x1p-4),
	    .mod_fx_feedback = deluge::dsp::q<31>(0.125),
	    .eq = {.bass = deluge::dsp::Q<31>::from_raw(0x20000000),
		       .treble = deluge::dsp::Q<31>::from_raw(-0x10000000),
		       .bass_frequency = deluge::dsp::Q<31>::from_raw(0x10000000),
		       .treble_frequency = deluge::dsp::Q<31>::from_raw(-0x10000000)},
	    .delay = {},
	    .stereo = w.stereo,
	    .grain_send = deluge::dsp::Q<31>::from_raw(0x08000000),
	    .noise = &deluge::synth_noise,
	};
}

/// @brief The block's delay working state on @p core's delay, as an owner sets it up before rendering.
inline fx::Delay::State delay_state(fx::ChainCore& core, const Workload& w, const fx::EffectStates& s, bool sound) {
	// A 1,024-frame tape: echoes within the workload.
	return core.delay().begin_block(deluge::dsp::Q<24>::from_raw(16777216 * 16),
	                                deluge::dsp::Q<31>::from_raw(w.delay ? 0x30000000 : 0), s.delay, 0x00800000, sound);
}

inline constexpr fx::BitcrushParams kBitcrush{.bitcrush = deluge::dsp::q<31>(-0.5),
                                              .sample_rate_reduction = deluge::dsp::q<31>(-0.5)};

inline constexpr fx::FilterParams kFilter{
    .lpf_frequency = deluge::dsp::q<31>(0.375),
    .lpf_resonance = deluge::dsp::q<29>(0.5),
    .lpf_morph = {},
    .hpf_frequency = deluge::dsp::q<31>(0x1p-5),
    .hpf_resonance = deluge::dsp::q<29>(0.25),
    .hpf_morph = {},
    .lpf_frequency_param = deluge::dsp::q<31>(0.375),
    .lpf_morph_param = fx::kMorphMinimum,
    .hpf_frequency_param = deluge::dsp::q<31>(-0.5),
    .hpf_morph_param = fx::kMorphMinimum,
    .allow_oversampling = true,
};

} // namespace chain_workloads
