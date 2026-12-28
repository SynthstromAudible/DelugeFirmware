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
/// @brief The float_pool list's cases: the BLEP voice through audio::pool::VoicePool, held at one shape or churning
/// between two. One pool, a static, serves every case.

#include "bench/cases.h"

#include "board_config.h" // PLACE_SDRAM_BSS

#include "memory/heaps.h"

import std.compat;
import deluge.base.contract;
import deluge.dsp.fp.osc;
import deluge.dsp.fp.shaping;
import deluge.dsp.fp.wavetable;
using namespace deluge::site::literals;

namespace deluge::bench {

namespace {

/// @brief Samples rendered at setup to bring the held parts into sustain: the program's stages end well within.
constexpr std::size_t kSustainSamples = 8192;

/// @brief The pool every case sets up afresh.
std::optional<FloatPool> float_pool_storage;

/// @brief A part's block values: FloatBlepVoiceSettings' lane (note − 60), for any pool of the BLEP voice.
template <class Pool = FloatPool>
void pool_controls(const typename Pool::Part& part, typename Pool::Blocks& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const dsp::f32 t = part.on.note - 60.f;
	instruments::modern::audio::pool::write_blocks(
	    {.frequency = 0.0041f + (0.0137f * t), .cutoff = 0.03f + (0.05f * t), .q = 0.8f + t, .gain = 0.3f + (0.2f * t)},
	    blocks);
}

/// @brief @p pool, fresh, set up for blocks of @p n with @p parts parts noted on and rendered into sustain.
template <class Pool>
void setup_blep_pool(Pool& pool, std::size_t n, std::size_t parts) {
	const instruments::modern::audio::pool::BlepVoiceSound sound{.envelope = {.program = float_voice_program(0)}};
	pool.set_shared(instruments::modern::audio::pool::shared_for(sound));
	pool.set_settings(instruments::modern::audio::pool::settings_for(sound));
	pool.set_fade_samples(static_cast<dsp::f32>(n));
	for (std::size_t p = 0; p < parts; ++p) {
		std::ignore = pool.note_on({.note = 60.f + static_cast<dsp::f32>(p)}, static_cast<uint32_t>(p + 1));
	}
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	for (std::size_t done = 0; done < kSustainSamples; done += n) {
		pool.render(n, pool_controls<Pool>);
	}
}

/// @brief The pool, made afresh for blocks of @p n with @p parts parts noted on and rendered into sustain.
FloatPool& fresh_pool(std::size_t n, std::size_t parts) {
	FloatPool& pool = float_pool_storage.emplace();
	setup_blep_pool(pool, n, parts);
	return pool;
}

} // namespace

template <std::size_t kParts>
void FloatPoolCase<kParts>::setup(std::size_t n) {
	flush_.enable();
	std::ignore = fresh_pool(n, kParts);
}

template <std::size_t kParts>
void FloatPoolCase<kParts>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	float_pool_storage->render(n, pool_controls<>);
}

template class FloatPoolCase<1>;
template class FloatPoolCase<2>;
template class FloatPoolCase<3>;
template class FloatPoolCase<4>;
template class FloatPoolCase<5>;
template class FloatPoolCase<8>;

void FloatPoolChurnCase::setup(std::size_t n) {
	flush_.enable();
	std::ignore = fresh_pool(n, 2);
	block_ = 0;
	order_ = 2;
	third_ = 0;
}

void FloatPoolChurnCase::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	FloatPool& pool = *float_pool_storage;
	switch (block_ % 3) {
	case 0:
		third_ = pool.note_on({.note = 62.f}, ++order_);
		break;
	case 1:
		pool.release(third_);
		pool.cull(1); // the released part goes first
		break;
	default:
		break;
	}
	++block_;
	pool.render(n, pool_controls<>);
}

namespace {

/// @brief A pool made in the app's on-chip heap, as a host makes one, not in static storage: a warp pool with its fade
/// slots and crossfade scratch is more than the float_instrument image's on-chip RAM has room for beside the
/// instrument.
template <class P>
class HeapPool {
public:
	HeapPool() = default;
	HeapPool(const HeapPool&) = delete;
	HeapPool& operator=(const HeapPool&) = delete;
	HeapPool(HeapPool&&) = delete;
	HeapPool& operator=(HeapPool&&) = delete;
	~HeapPool() { reset(); }
	/// @brief A fresh pool, the last one freed.
	P& emplace() {
		reset();
		void* memory = memory::alloc_fast(sizeof(P), alignof(P));
		deluge::contract::audit(memory != nullptr, "the bench image's heap holds the pool"_f);
		pool_ = std::construct_at(static_cast<P*>(memory));
		return *pool_;
	}
	P& operator*() const { return *pool_; }
	P* operator->() const { return pool_; }
	/// @brief Frees the pool, if any.
	void reset() {
		if (pool_ != nullptr) {
			std::destroy_at(pool_);
			memory::dealloc(pool_);
			pool_ = nullptr;
		}
	}

private:
	P* pool_ = nullptr;
};

/// @brief The warp pool every warp case sets up afresh.
HeapPool<FloatWarpPool> float_warp_pool_storage;

namespace wt = dsp::fp::wavetable;

/// The wavetable cases' table, in SDRAM as a loaded table's bands are: room for 256 frames (about 4.8 MiB).
alignas(16) PLACE_SDRAM_BSS std::array<int16_t, wt::table_samples(256)> pool_table_samples;

/// @brief A @p frames-frame table in the built layout, its samples a hash of (frame, band, index), each band's gain
/// 2^-15: the read costs what a built table's does (the loop's work and its memory traffic depend on the layout, not
/// the values), without linking the table builder, which this list's image has no room for. Written again only when
/// @p frames changes.
[[nodiscard]] const wt::View* pool_table(uint32_t frames) {
	static wt::View view{};
	if (view.frames == frames) {
		return &view;
	}
	for (std::size_t b = 0; b < dsp::fp::kSawBands; ++b) {
		int16_t* band = pool_table_samples.data() + wt::band_offset(frames, b);
		for (uint32_t j = 0; j < wt::stored_frames(frames); ++j) {
			int16_t* row = band + (j * wt::row_samples(b));
			for (std::size_t n = 0; n < dsp::fp::band_size(b); ++n) {
				uint32_t h = (j * 0x85EBCA77U) ^ (static_cast<uint32_t>(b) * 0x27D4EB2FU)
				             ^ (static_cast<uint32_t>(n) * 0xC2B2AE3DU);
				h ^= h >> 16;
				h *= 0x85EBCA6BU;
				h ^= h >> 13;
				row[n] = static_cast<int16_t>(h >> 16);
			}
			row[dsp::fp::band_size(b)] = row[0];
		}
		view.gain[b] = 0x1p-15f;
	}
	view.samples = pool_table_samples.data();
	view.frames = frames;
	return &view;
}

/// @brief The warp cases' sounds (WarpPoolSound): osc 2 a triangle in each.
[[nodiscard]] instruments::modern::audio::pool::WarpSound warp_sound(WarpPoolSound sound, bool dire) {
	using dsp::fp::warp::Mode;
	using dsp::fp::warp::Shape;
	using instruments::modern::audio::pool::WarpSlotSound;
	instruments::modern::audio::pool::WarpSound s;
	switch (sound) {
	case WarpPoolSound::PLAIN:
		s.osc[0] = {.shape = dsp::fp::warp::Shape::SAW,
		            .slots = {WarpSlotSound{.mode = Mode::FM_PHASE}, WarpSlotSound{.mode = Mode::FOLD}}};
		break;
	case WarpPoolSound::PLAIN_NO_FOLD:
		s.osc[0] = {.shape = dsp::fp::warp::Shape::SAW,
		            .slots = {WarpSlotSound{.mode = Mode::FM_PHASE}, WarpSlotSound{}}};
		break;
	case WarpPoolSound::SUPER:
		s.osc[0] = {.shape = dsp::fp::warp::Shape::SAW, .slots = {WarpSlotSound{.mode = Mode::SUPER}, WarpSlotSound{}}};
		break;
	case WarpPoolSound::SUPER_PM:
		s.osc[0] = {.shape = dsp::fp::warp::Shape::SAW,
		            .slots = {WarpSlotSound{.mode = Mode::SUPER}, WarpSlotSound{.mode = Mode::FM_PHASE}}};
		break;
	case WarpPoolSound::WT:
		s.osc[0] = {.shape = Shape::WAVETABLE,
		            .slots = {WarpSlotSound{.mode = Mode::FM_LINEAR}, WarpSlotSound{.mode = Mode::SCAN}},
		            .table = pool_table(64)};
		break;
	case WarpPoolSound::WT2D:
		s.osc[0] = {.shape = Shape::WAVETABLE_2D,
		            .slots = {WarpSlotSound{.mode = Mode::FM_LINEAR}, WarpSlotSound{.mode = Mode::SCAN}},
		            .table = pool_table(256)};
		break;
	case WarpPoolSound::WT_SUPER:
		s.osc[0] = {.shape = Shape::WAVETABLE_2D,
		            .slots = {WarpSlotSound{.mode = Mode::SUPER}, WarpSlotSound{}},
		            .table = pool_table(256)};
		break;
	case WarpPoolSound::WT_SUPER_WARPED:
		s.osc[0] = {.shape = Shape::WAVETABLE_2D,
		            .slots = {WarpSlotSound{.mode = Mode::SUPER}, WarpSlotSound{.mode = Mode::FM_LINEAR}},
		            .table = pool_table(256)};
		break;
	}
	s.osc[1] = {.shape = dsp::fp::warp::Shape::TRIANGLE};
	s.dire = dire;
	return s;
}

/// @brief The warp source's Shared for the case being set up, which the controls read.
instruments::modern::audio::pool::WarpStage::Shared warp_shared{};
/// @brief The case's slot wets: FM linear's dry blend at 0.5 in the wavetable cases (SUPER's slot kept at 1), else 1.
std::array<dsp::f32, 2> warp_wets{1.f, 1.f};

void warp_pool_controls(const FloatWarpPool::Part& part, FloatWarpPool::Blocks& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const dsp::f32 t = part.on.note - 60.f;
	const dsp::f32 f = 0.0041f + (0.0137f * t);
	instruments::modern::audio::pool::WarpPartControls c;
	// Position and angle read only on a wavetable shape (the WT cases' 0.5 and 45°).
	c.osc = {dsp::fp::warp::OscSettings{.frequency = f, .position = 0.5f, .angle = 45.f},
	         dsp::fp::warp::OscSettings{.frequency = f * 0.5f}};
	c.slots[0] = {dsp::fp::warp::SlotSettings{.depth = 0.6f, .wet = warp_wets[0]},
	              dsp::fp::warp::SlotSettings{.depth = 0.3f, .wet = warp_wets[1]}};
	c.level1 = 0.6f;
	c.level2 = 0.4f;
	std::get<0>(blocks) = instruments::modern::audio::pool::WarpStage::block(warp_shared, c);
	std::get<1>(blocks) =
	    instruments::modern::audio::pool::SvfStage::block({.cutoff = 0.03f + (0.05f * t), .q = 0.8f + t});
	std::get<2>(blocks).gain = 0.3f + (0.2f * t);
}

} // namespace

template <std::size_t kParts, bool kDire, WarpPoolSound kSound>
void FloatWarpPoolCase<kParts, kDire, kSound>::setup(std::size_t n) {
	flush_.enable();
	dsp::fp::build_saw_bands();
	dsp::fp::build_tri_bands();
	warp_shared = instruments::modern::audio::pool::warp_shared_for(warp_sound(kSound, kDire));
	const bool blend = kSound == WarpPoolSound::WT || kSound == WarpPoolSound::WT2D;
	warp_wets = {blend ? 0.5f : 1.f, blend || kSound == WarpPoolSound::WT_SUPER_WARPED ? 0.5f : 1.f};
	FloatWarpPool& pool = float_warp_pool_storage.emplace();
	pool.set_shared({warp_shared, instruments::modern::audio::pool::SvfStage::Shared{},
	                 instruments::modern::audio::pool::AmpStage::Shared{}});
	pool.set_settings({instruments::modern::audio::pool::NoSettings{}, instruments::modern::audio::pool::NoSettings{},
	                   instruments::modern::audio::pool::AmpStage::SettingsT{
	                       .program = dsp::fp::Envelope::coefficients({.program = float_voice_program(0)})}});
	pool.set_fade_samples(static_cast<dsp::f32>(n));
	for (std::size_t p = 0; p < kParts; ++p) {
		std::ignore = pool.note_on({.note = 60.f + static_cast<dsp::f32>(p)}, static_cast<uint32_t>(p + 1));
	}
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	for (std::size_t done = 0; done < kSustainSamples; done += n) {
		pool.render(n, warp_pool_controls);
	}
}

template <std::size_t kParts, bool kDire, WarpPoolSound kSound>
void FloatWarpPoolCase<kParts, kDire, kSound>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	float_warp_pool_storage->render(n, warp_pool_controls);
}

namespace {
/// @brief The pool every tone case sets up afresh.
HeapPool<FloatTonePool> float_tone_pool_storage;

/// @brief A tone case's block values, as a row writes them on path @p kPath (tone_blocks: the LPG's rates and the
/// strike's attack only on its paths): the warp source's as warp_pool_controls writes them, the shaper at 0.6, the SVF
/// as theirs, the LPG at level 0.8, colour 1 and decay 1.
template <instruments::modern::audio::pool::FilterAmpPath kPath, class Pool = FloatTonePool>
void tone_pool_controls(const typename Pool::Part& part, typename Pool::Blocks& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr dsp::f32 kRate = 44100.f;
	const dsp::f32 t = part.on.note - 60.f;
	const dsp::f32 f = 0.0041f + (0.0137f * t);
	instruments::modern::audio::pool::WarpPartControls c;
	c.osc = {dsp::fp::warp::OscSettings{.frequency = f}, dsp::fp::warp::OscSettings{.frequency = f * 0.5f}};
	c.slots[0] = {dsp::fp::warp::SlotSettings{.depth = 0.6f, .wet = 1.f},
	              dsp::fp::warp::SlotSettings{.depth = 0.3f, .wet = 1.f}};
	c.level1 = 0.6f;
	c.level2 = 0.4f;
	std::get<0>(blocks) = instruments::modern::audio::pool::WarpStage::block(warp_shared, c);
	instruments::modern::audio::pool::tone_blocks<dsp::f32>(
	    {.cutoff_hz = (0.03f + (0.05f * t)) * kRate,
		 .q = 0.8f + t,
		 .shaper_amount = 0.6f,
		 .level = 0.8f,
		 .colour = 1.f,
		 .decay = 1.f,
		 .pitch = kPath == instruments::modern::audio::pool::FilterAmpPath::SvfAmp ? 0.f : f},
	    kRate, kPath, std::get<1>(blocks), std::get<2>(blocks));
}
} // namespace

namespace {
/// @brief Sets the tone pool up afresh with @p parts parts held into sustain, its shaper @p shaper and path @p kPath:
/// what every tone case's setup does.
template <instruments::modern::audio::pool::FilterAmpPath kPath, class Pool>
void setup_tone_pool(HeapPool<Pool>& storage, std::size_t n, std::size_t parts,
                     instruments::modern::audio::pool::ShaperStage::Shared shaper) {
	dsp::fp::build_saw_bands();
	dsp::fp::build_tri_bands();
	dsp::fp::build_macro_curves();
	warp_shared = instruments::modern::audio::pool::warp_shared_for(warp_sound(WarpPoolSound::PLAIN, false));
	Pool& pool = storage.emplace();
	pool.set_shared({warp_shared, shaper, instruments::modern::audio::pool::FilterAmpStage::Shared{.path = kPath}});
	pool.set_settings({instruments::modern::audio::pool::NoSettings{}, instruments::modern::audio::pool::NoSettings{},
	                   instruments::modern::audio::pool::FilterAmpStage::SettingsT{
	                       .program = dsp::fp::Envelope::coefficients({.program = float_voice_program(0)})}});
	pool.set_fade_samples(static_cast<dsp::f32>(n));
	for (std::size_t p = 0; p < parts; ++p) {
		std::ignore = pool.note_on({.note = 60.f + static_cast<dsp::f32>(p)}, static_cast<uint32_t>(p + 1));
	}
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	for (std::size_t done = 0; done < kSustainSamples; done += n) {
		pool.render(n, tone_pool_controls<kPath, Pool>);
	}
}

/// @brief The pool the sample_lanes cases set up afresh: room for 8 parts, so every count runs in one pool type.
HeapPool<SampleLanesTonePool> sample_lanes_pool_storage;

/// @brief The SDRAM sweep_cache walks, never read for its values.
alignas(32) PLACE_SDRAM_BSS std::array<uint32_t, kCacheSweepBytes / sizeof(uint32_t)> cache_sweep;
} // namespace

template <std::size_t kParts, instruments::modern::audio::pool::ShaperKind kShaper,
          instruments::modern::audio::pool::FilterAmpPath kPath>
void FloatTonePoolCase<kParts, kShaper, kPath>::setup(std::size_t n) {
	flush_.enable();
	setup_tone_pool<kPath>(float_tone_pool_storage, n, kParts, {.kind = kShaper});
}

void sweep_cache() {
	constexpr std::size_t kLineWords = 32 / sizeof(uint32_t);
	for (std::size_t i = 0; i < cache_sweep.size(); i += kLineWords) {
		// volatile, so the read and the write each reach the cache: the sweep's whole point
		volatile uint32_t& word = cache_sweep[i];
		word = word + 1;
	}
}

template <std::size_t kParts, instruments::modern::audio::pool::ShaperKind kShaper,
          instruments::modern::audio::pool::LaneLayout kLayout, bool kCold>
void SampleLanesToneCase<kParts, kShaper, kLayout, kCold>::setup(std::size_t n) {
	flush_.enable();
	setup_tone_pool<instruments::modern::audio::pool::FilterAmpPath::SvfAmp>(sample_lanes_pool_storage, n, kParts,
	                                                                         {.kind = kShaper, .layout = kLayout});
}

template <std::size_t kParts, instruments::modern::audio::pool::ShaperKind kShaper,
          instruments::modern::audio::pool::LaneLayout kLayout, bool kCold>
void SampleLanesToneCase<kParts, kShaper, kLayout, kCold>::block(std::size_t n) {
	if constexpr (kCold) {
		sweep_cache();
	}
	[[maybe_unused]] const auto flush = flush_.scope();
	sample_lanes_pool_storage->render(
	    n, tone_pool_controls<instruments::modern::audio::pool::FilterAmpPath::SvfAmp, SampleLanesTonePool>);
}

template <std::size_t kParts, instruments::modern::audio::pool::ShaperKind kShaper,
          instruments::modern::audio::pool::FilterAmpPath kPath>
void FloatTonePoolCase<kParts, kShaper, kPath>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	float_tone_pool_storage->render(n, tone_pool_controls<kPath>);
}

namespace {
/// @brief The resonator pool every resonator case sets up afresh, and its lines: one region a slot, as the generation
/// strides them (a cache line past the line's bytes, rounded), from the on-chip heap (RENDER), else SDRAM.
HeapPool<FloatResonatorPool> float_resonator_pool_storage;
constexpr std::size_t kResonatorStride = (((std::max(instruments::modern::audio::pool::ResonatorStage::line_bytes(
                                                         instruments::modern::audio::pool::ResonatorKind::String),
                                                     instruments::modern::audio::pool::ResonatorStage::line_bytes(
                                                         instruments::modern::audio::pool::ResonatorKind::Body))
                                            + 31)
                                           / 32)
                                          * 32)
                                         + 32; // the largest kind's line, as the generation sizes a slot
// Every kind's line fits a slot: a stride under one kind's line would run its parts' lines into each other
static_assert(kResonatorStride >= instruments::modern::audio::pool::ResonatorStage::line_bytes(
                  instruments::modern::audio::pool::ResonatorKind::Body)
              && kResonatorStride >= instruments::modern::audio::pool::ResonatorStage::line_bytes(
                     instruments::modern::audio::pool::ResonatorKind::String));
std::byte* resonator_lines() {
	static std::byte* lines = [] {
		const std::size_t bytes =
		    ((4 + instruments::modern::audio::pool::kFadeSlots) * kResonatorStride) // the pool's capacity
		    + (instruments::modern::audio::pool::kLineScratchFloats * sizeof(dsp::f32));
		void* p = memory::alloc_sram(bytes, 32);
		if (p == nullptr) {
			p = memory::alloc_sdram(bytes, 32); // a spill: the figures then read SDRAM's
		}
		return static_cast<std::byte*>(p);
	}();
	return lines;
}
/// @return What strikes or drives a resonator pool case's kind: String a burst, Modal and Body a mallet, Bowed its
/// bow.
constexpr instruments::modern::audio::pool::ExciterKind
resonator_pool_exciter(instruments::modern::audio::pool::ResonatorKind kind) {
	switch (kind) {
	case instruments::modern::audio::pool::ResonatorKind::Modal:
		return instruments::modern::audio::pool::ExciterKind::Mallet;
	case instruments::modern::audio::pool::ResonatorKind::Bowed:
		return instruments::modern::audio::pool::ExciterKind::Bow;
	case instruments::modern::audio::pool::ResonatorKind::Body:
		return instruments::modern::audio::pool::ExciterKind::Mallet;
	case instruments::modern::audio::pool::ResonatorKind::String:
		break;
	}
	return instruments::modern::audio::pool::ExciterKind::Noise;
}
uint32_t resonator_block = 0; ///< Blocks rendered: a gliding case's vibrato phase.

template <bool kGlide, class Pool = FloatResonatorPool>
void resonator_pool_controls(const typename Pool::Part& part, typename Pool::Blocks& blocks) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	constexpr dsp::f32 kRate = 44100.f;
	const dsp::f32 vibrato = kGlide ? 0.1f * static_cast<dsp::f32>(resonator_block % 8) : 0.f; // semitones
	auto& s = std::get<0>(blocks);
	s.frequency = (440.f * std::exp2(((part.on.note + vibrato) - 69.f) / 12.f)) / kRate;
	s.decay = 2.f * kRate; // the engine's defaults: a 2 s ring, the pickup at 0.3
	s.brightness = 0.5f;   // the FIR's b = 0.125
	s.position = 0.3f;
	s.structure = 0.4f; // the engine's defaults: marimba, a middling material
	s.character = 0.5f;
	s.release_damping = 0.5f;
	s.exciter_level = 0.8f;
	s.exciter_shape = 0.665f; // a 2,000-sample burst
	instruments::modern::audio::pool::tone_blocks<dsp::f32>(
	    {.cutoff_hz = 8000.f,
		 .q = 0.8f,
		 .shaper_amount = 0.f,
		 .level = 0.8f,
		 .colour = 1.f,
		 .decay = 1.f,
		 .pitch = 0.f},
	    kRate, instruments::modern::audio::pool::FilterAmpPath::SvfAmp, std::get<1>(blocks), std::get<2>(blocks));
}
} // namespace

namespace {
/// @brief @p pool, fresh, set up for blocks of @p n with @p parts parts of @p kind on the shared lines, held into
/// sustain: what every resonator case's setup does.
template <bool kGlide, class Pool>
void setup_resonator_pool(Pool& pool, std::size_t n, std::size_t parts,
                          instruments::modern::audio::pool::ResonatorKind kind) {
	pool.set_lines({.base = resonator_lines(),
	                .stride = kResonatorStride,
	                .scratch = reinterpret_cast<dsp::f32*>( // NOLINT(*-reinterpret-cast)
	                    resonator_lines() + ((4 + instruments::modern::audio::pool::kFadeSlots) * kResonatorStride))});
	pool.set_shared({instruments::modern::audio::pool::ResonatorStage::Shared{},
	                 instruments::modern::audio::pool::ShaperStage::Shared{
	                     .kind = instruments::modern::audio::pool::ShaperKind::None},
	                 instruments::modern::audio::pool::FilterAmpStage::Shared{
	                     .path = instruments::modern::audio::pool::FilterAmpPath::SvfAmp}});
	pool.set_settings({instruments::modern::audio::pool::ResonatorStage::SettingsT{
	                       .exciter = resonator_pool_exciter(kind), .resonator = kind},
	                   instruments::modern::audio::pool::NoSettings{},
	                   instruments::modern::audio::pool::FilterAmpStage::SettingsT{
	                       .program = dsp::fp::Envelope::coefficients({.program = float_voice_program(0)})}});
	pool.set_fade_samples(static_cast<dsp::f32>(n));
	for (std::size_t p = 0; p < parts; ++p) {
		std::ignore = pool.note_on({.note = 45.f + (5.f * static_cast<dsp::f32>(p))}, static_cast<uint32_t>(p + 1));
	}
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	resonator_block = 0;
	for (std::size_t done = 0; done < kSustainSamples; done += n) {
		pool.render(n, resonator_pool_controls<kGlide, Pool>);
		++resonator_block;
	}
}
} // namespace

template <std::size_t kParts, bool kGlide, instruments::modern::audio::pool::ResonatorKind kKind>
void FloatResonatorPoolCase<kParts, kGlide, kKind>::setup(std::size_t n) {
	flush_.enable();
	dsp::fp::build_macro_curves();
	FloatResonatorPool& pool = float_resonator_pool_storage.emplace();
	setup_resonator_pool<kGlide>(pool, n, kParts, kKind);
}

template <std::size_t kParts, bool kGlide, instruments::modern::audio::pool::ResonatorKind kKind>
void FloatResonatorPoolCase<kParts, kGlide, kKind>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	float_resonator_pool_storage->render(n, resonator_pool_controls<kGlide>);
	++resonator_block;
}

template class FloatResonatorPoolCase<1, false, instruments::modern::audio::pool::ResonatorKind::String>;
template class FloatResonatorPoolCase<2, false, instruments::modern::audio::pool::ResonatorKind::String>;
template class FloatResonatorPoolCase<4, false, instruments::modern::audio::pool::ResonatorKind::String>;
template class FloatResonatorPoolCase<1, true, instruments::modern::audio::pool::ResonatorKind::String>;
template class FloatResonatorPoolCase<2, true, instruments::modern::audio::pool::ResonatorKind::String>;
template class FloatResonatorPoolCase<4, true, instruments::modern::audio::pool::ResonatorKind::String>;
template class FloatResonatorPoolCase<1, false, instruments::modern::audio::pool::ResonatorKind::Modal>;
template class FloatResonatorPoolCase<2, false, instruments::modern::audio::pool::ResonatorKind::Modal>;
template class FloatResonatorPoolCase<4, false, instruments::modern::audio::pool::ResonatorKind::Modal>;
template class FloatResonatorPoolCase<1, true, instruments::modern::audio::pool::ResonatorKind::Modal>;
template class FloatResonatorPoolCase<2, true, instruments::modern::audio::pool::ResonatorKind::Modal>;
template class FloatResonatorPoolCase<4, true, instruments::modern::audio::pool::ResonatorKind::Modal>;
template class FloatResonatorPoolCase<1, false, instruments::modern::audio::pool::ResonatorKind::Bowed>;
template class FloatResonatorPoolCase<2, false, instruments::modern::audio::pool::ResonatorKind::Bowed>;
template class FloatResonatorPoolCase<4, false, instruments::modern::audio::pool::ResonatorKind::Bowed>;
template class FloatResonatorPoolCase<1, true, instruments::modern::audio::pool::ResonatorKind::Bowed>;
template class FloatResonatorPoolCase<2, true, instruments::modern::audio::pool::ResonatorKind::Bowed>;
template class FloatResonatorPoolCase<4, true, instruments::modern::audio::pool::ResonatorKind::Bowed>;
template class FloatResonatorPoolCase<1, false, instruments::modern::audio::pool::ResonatorKind::Body>;
template class FloatResonatorPoolCase<2, false, instruments::modern::audio::pool::ResonatorKind::Body>;
template class FloatResonatorPoolCase<4, false, instruments::modern::audio::pool::ResonatorKind::Body>;
template class FloatResonatorPoolCase<1, true, instruments::modern::audio::pool::ResonatorKind::Body>;
template class FloatResonatorPoolCase<2, true, instruments::modern::audio::pool::ResonatorKind::Body>;
template class FloatResonatorPoolCase<4, true, instruments::modern::audio::pool::ResonatorKind::Body>;

#define DELUGE_TONE_CASES(KIND, PATH)                                                                                  \
	template class FloatTonePoolCase<1, instruments::modern::audio::pool::ShaperKind::KIND,                            \
	                                 instruments::modern::audio::pool::FilterAmpPath::PATH>;                           \
	template class FloatTonePoolCase<2, instruments::modern::audio::pool::ShaperKind::KIND,                            \
	                                 instruments::modern::audio::pool::FilterAmpPath::PATH>;                           \
	template class FloatTonePoolCase<4, instruments::modern::audio::pool::ShaperKind::KIND,                            \
	                                 instruments::modern::audio::pool::FilterAmpPath::PATH>;
DELUGE_TONE_CASES(None, SvfAmp)
DELUGE_TONE_CASES(None, LpgFollow)
DELUGE_TONE_CASES(None, LpgStrike)
DELUGE_TONE_CASES(Fold, SvfAmp)
DELUGE_TONE_CASES(Fold2, SvfAmp)
DELUGE_TONE_CASES(Parabolic, SvfAmp)
DELUGE_TONE_CASES(Table, SvfAmp)
DELUGE_TONE_CASES(Crush, SvfAmp)
DELUGE_TONE_CASES(Drive, SvfAmp)

#define DELUGE_SAMPLE_LANES_CASES(PARTS, KIND)                                                                         \
	template class SampleLanesToneCase<PARTS, instruments::modern::audio::pool::ShaperKind::KIND,                      \
	                                   instruments::modern::audio::pool::LaneLayout::VoiceLanes, false>;               \
	template class SampleLanesToneCase<PARTS, instruments::modern::audio::pool::ShaperKind::KIND,                      \
	                                   instruments::modern::audio::pool::LaneLayout::SampleLanes, false>;              \
	template class SampleLanesToneCase<PARTS, instruments::modern::audio::pool::ShaperKind::KIND,                      \
	                                   instruments::modern::audio::pool::LaneLayout::VoiceLanes, true>;                \
	template class SampleLanesToneCase<PARTS, instruments::modern::audio::pool::ShaperKind::KIND,                      \
	                                   instruments::modern::audio::pool::LaneLayout::SampleLanes, true>;
#define DELUGE_SAMPLE_LANES_KIND(KIND)                                                                                 \
	DELUGE_SAMPLE_LANES_CASES(1, KIND)                                                                                 \
	DELUGE_SAMPLE_LANES_CASES(2, KIND)                                                                                 \
	DELUGE_SAMPLE_LANES_CASES(3, KIND)                                                                                 \
	DELUGE_SAMPLE_LANES_CASES(4, KIND)                                                                                 \
	DELUGE_SAMPLE_LANES_CASES(5, KIND)                                                                                 \
	DELUGE_SAMPLE_LANES_CASES(8, KIND)
DELUGE_SAMPLE_LANES_KIND(Fold)
DELUGE_SAMPLE_LANES_KIND(Fold2)
DELUGE_SAMPLE_LANES_KIND(Parabolic)
DELUGE_SAMPLE_LANES_KIND(Table)
DELUGE_SAMPLE_LANES_KIND(Crush)
DELUGE_SAMPLE_LANES_KIND(Drive)
#undef DELUGE_TONE_CASES

template <std::size_t kParts>
void FloatWarpEntryCase<kParts>::setup(std::size_t n) {
	flush_.enable();
	dsp::fp::build_saw_bands();
	dsp::fp::build_tri_bands();
	warp_shared = instruments::modern::audio::pool::warp_shared_for(warp_sound(WarpPoolSound::PLAIN, false));
	warp_wets = {1.f, 1.f};
	FloatWarpPool& pool = float_warp_pool_storage.emplace();
	pool.set_shared({warp_shared, instruments::modern::audio::pool::SvfStage::Shared{},
	                 instruments::modern::audio::pool::AmpStage::Shared{}});
	pool.set_settings({instruments::modern::audio::pool::NoSettings{}, instruments::modern::audio::pool::NoSettings{},
	                   instruments::modern::audio::pool::AmpStage::SettingsT{
	                       .program = dsp::fp::Envelope::coefficients({.program = float_voice_program(0)})}});
	pool.set_fade_samples(static_cast<dsp::f32>(n));
	voices_ = {};
	order_ = 0;
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	for (int b = 0; b < 4; ++b) {
		block(n);
	}
}

template <std::size_t kParts>
void FloatWarpEntryCase<kParts>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	FloatWarpPool& pool = *float_warp_pool_storage;
	const auto offset = static_cast<uint32_t>(std::min<std::size_t>(37, n - 1));
	for (std::size_t p = 0; p < kParts; ++p) {
		if (voices_[p] != 0) {
			pool.fade(voices_[p]);
		}
		voices_[p] = pool.note_on({.note = 60.f + static_cast<dsp::f32>(p), .offset = offset}, ++order_);
	}
	pool.render(n, warp_pool_controls);
}

template class FloatWarpEntryCase<1>;
template class FloatWarpEntryCase<2>;

namespace {
/// @brief The PLAIN sound, or PLAIN_NO_FOLD.
[[nodiscard]] FloatWarpPool::Shared plain_shared(bool folded) {
	const instruments::modern::audio::pool::WarpSound sound =
	    warp_sound(folded ? WarpPoolSound::PLAIN : WarpPoolSound::PLAIN_NO_FOLD, false);
	return {instruments::modern::audio::pool::warp_shared_for(sound),
	        instruments::modern::audio::pool::SvfStage::Shared{}, instruments::modern::audio::pool::AmpStage::Shared{}};
}
} // namespace

template <std::size_t kParts>
void FloatWarpCrossfadeCase<kParts>::setup(std::size_t n) {
	flush_.enable();
	dsp::fp::build_saw_bands();
	dsp::fp::build_tri_bands();
	folded_ = true;
	blocks_ = 0;
	const FloatWarpPool::Shared shared = plain_shared(folded_);
	warp_shared = std::get<0>(shared);
	warp_wets = {1.f, 1.f};
	FloatWarpPool& pool = float_warp_pool_storage.emplace();
	pool.set_shared(shared);
	pool.set_settings({instruments::modern::audio::pool::NoSettings{}, instruments::modern::audio::pool::NoSettings{},
	                   instruments::modern::audio::pool::AmpStage::SettingsT{
	                       .program = dsp::fp::Envelope::coefficients({.program = float_voice_program(0)})}});
	pool.set_fade_samples(static_cast<dsp::f32>(n));
	for (std::size_t p = 0; p < kParts; ++p) {
		std::ignore = pool.note_on({.note = 60.f + static_cast<dsp::f32>(p)}, static_cast<uint32_t>(p + 1));
	}
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	for (std::size_t done = 0; done < kSustainSamples; done += n) {
		pool.render(n, warp_pool_controls);
	}
}

template <std::size_t kParts>
void FloatWarpCrossfadeCase<kParts>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	FloatWarpPool& pool = *float_warp_pool_storage;
	if (++blocks_ % 8 == 0) {
		folded_ = !folded_;
		const FloatWarpPool::Shared shared = plain_shared(folded_);
		warp_shared = std::get<0>(shared);
		pool.set_shared(shared);
	}
	pool.render(n, warp_pool_controls);
}

template class FloatWarpCrossfadeCase<1>;
template class FloatWarpCrossfadeCase<4>;

template class FloatWarpPoolCase<1>;
template class FloatWarpPoolCase<2>;
template class FloatWarpPoolCase<4>;
template class FloatWarpPoolCase<4, true>;
template class FloatWarpPoolCase<1, false, WarpPoolSound::PLAIN_NO_FOLD>;
template class FloatWarpPoolCase<4, false, WarpPoolSound::PLAIN_NO_FOLD>;
template class FloatWarpPoolCase<1, false, WarpPoolSound::SUPER>;
template class FloatWarpPoolCase<2, false, WarpPoolSound::SUPER>;
template class FloatWarpPoolCase<4, false, WarpPoolSound::SUPER>;
template class FloatWarpPoolCase<1, false, WarpPoolSound::SUPER_PM>;
template class FloatWarpPoolCase<2, false, WarpPoolSound::SUPER_PM>;
template class FloatWarpPoolCase<4, false, WarpPoolSound::SUPER_PM>;
template class FloatWarpPoolCase<1, false, WarpPoolSound::WT>;
template class FloatWarpPoolCase<2, false, WarpPoolSound::WT>;
template class FloatWarpPoolCase<4, false, WarpPoolSound::WT>;
template class FloatWarpPoolCase<1, false, WarpPoolSound::WT2D>;
template class FloatWarpPoolCase<2, false, WarpPoolSound::WT2D>;
template class FloatWarpPoolCase<4, false, WarpPoolSound::WT2D>;
template class FloatWarpPoolCase<1, false, WarpPoolSound::WT_SUPER>;
template class FloatWarpPoolCase<2, false, WarpPoolSound::WT_SUPER>;
template class FloatWarpPoolCase<4, false, WarpPoolSound::WT_SUPER>;
template class FloatWarpPoolCase<1, false, WarpPoolSound::WT_SUPER_WARPED>;
template class FloatWarpPoolCase<2, false, WarpPoolSound::WT_SUPER_WARPED>;
template class FloatWarpPoolCase<4, false, WarpPoolSound::WT_SUPER_WARPED>;

namespace {
/// @brief The look_ahead cases' pools of @p kVoice forced to @p kLook: one part each, up to four (a split's), each made
/// afresh on the app's heap.
template <LookAheadVoice kVoice, instruments::modern::audio::pool::LookAhead kLook>
struct LookAheadRig {
	using Chain = std::conditional_t<
	    kVoice == LookAheadVoice::Blep, instruments::modern::audio::pool::BlepVoiceChain,
	    std::conditional_t<kVoice == LookAheadVoice::Warp, instruments::modern::audio::pool::WarpToneChain,
		                   instruments::modern::audio::pool::ResonatorToneChain>>;
	using Pool = instruments::modern::audio::pool::OwnedPool<Chain, 1, kMaxBlock,
	                                                         instruments::modern::audio::pool::NoPartState, kLook>;
	static inline std::array<HeapPool<Pool>, 4> pools{};

	static void setup(std::size_t n, std::size_t index) {
		if constexpr (kVoice == LookAheadVoice::Blep) {
			setup_blep_pool(pools[index].emplace(), n, 1);
		}
		else if constexpr (kVoice == LookAheadVoice::Warp) {
			setup_tone_pool<instruments::modern::audio::pool::FilterAmpPath::SvfAmp>(
			    pools[index], n, 1, {.kind = instruments::modern::audio::pool::ShaperKind::None});
		}
		else {
			dsp::fp::build_macro_curves();
			setup_resonator_pool<false>(pools[index].emplace(), n, 1,
			                            instruments::modern::audio::pool::ResonatorKind::String);
		}
	}
	static void render(std::size_t n, std::size_t index) {
		if constexpr (kVoice == LookAheadVoice::Blep) {
			pools[index]->render(n, pool_controls<Pool>);
		}
		else if constexpr (kVoice == LookAheadVoice::Warp) {
			pools[index]->render(n, tone_pool_controls<instruments::modern::audio::pool::FilterAmpPath::SvfAmp, Pool>);
		}
		else {
			pools[index]->render(n, resonator_pool_controls<false, Pool>);
			++resonator_block;
		}
	}
	static void release() {
		for (HeapPool<Pool>& pool : pools) {
			pool.reset();
		}
	}
};

/// @brief Frees every look_ahead pool, the WFM case's too, so each case sets up on a heap holding none of them.
void release_look_ahead_pools() {
	using instruments::modern::audio::pool::LookAhead;
	LookAheadRig<LookAheadVoice::Blep, LookAhead::Off>::release();
	LookAheadRig<LookAheadVoice::Blep, LookAhead::On>::release();
	LookAheadRig<LookAheadVoice::Warp, LookAhead::Off>::release();
	LookAheadRig<LookAheadVoice::Warp, LookAhead::On>::release();
	LookAheadRig<LookAheadVoice::Resonator, LookAhead::Off>::release();
	LookAheadRig<LookAheadVoice::Resonator, LookAhead::On>::release();
	release_wfm_tone_pools();
}
} // namespace

template <LookAheadVoice kVoice, instruments::modern::audio::pool::LookAhead kLook, bool kCold>
void LookAheadMonoCase<kVoice, kLook, kCold>::setup(std::size_t n) {
	flush_.enable();
	release_look_ahead_pools();
	if constexpr (kVoice == LookAheadVoice::Wfm) {
		wfm_tone_setup(n, kLook);
	}
	else {
		LookAheadRig<kVoice, kLook>::setup(n, 0);
	}
}

template <LookAheadVoice kVoice, instruments::modern::audio::pool::LookAhead kLook, bool kCold>
void LookAheadMonoCase<kVoice, kLook, kCold>::block(std::size_t n) {
	if constexpr (kCold) {
		sweep_cache();
	}
	[[maybe_unused]] const auto flush = flush_.scope();
	if constexpr (kVoice == LookAheadVoice::Wfm) {
		wfm_tone_render(n, kLook);
	}
	else {
		LookAheadRig<kVoice, kLook>::render(n, 0);
	}
}

template <LookAheadVoice kVoice, std::size_t kParts>
void LookAheadSplitCase<kVoice, kParts>::setup(std::size_t n) {
	flush_.enable();
	release_look_ahead_pools();
	for (std::size_t p = 0; p < kParts; ++p) {
		LookAheadRig<kVoice, instruments::modern::audio::pool::LookAhead::On>::setup(n, p);
	}
}

template <LookAheadVoice kVoice, std::size_t kParts>
void LookAheadSplitCase<kVoice, kParts>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	for (std::size_t p = 0; p < kParts; ++p) {
		LookAheadRig<kVoice, instruments::modern::audio::pool::LookAhead::On>::render(n, p);
	}
}

#define DELUGE_LOOK_AHEAD_CASES(VOICE)                                                                                 \
	template class LookAheadMonoCase<LookAheadVoice::VOICE, instruments::modern::audio::pool::LookAhead::Off, false>;  \
	template class LookAheadMonoCase<LookAheadVoice::VOICE, instruments::modern::audio::pool::LookAhead::On, false>;   \
	template class LookAheadMonoCase<LookAheadVoice::VOICE, instruments::modern::audio::pool::LookAhead::Off, true>;   \
	template class LookAheadMonoCase<LookAheadVoice::VOICE, instruments::modern::audio::pool::LookAhead::On, true>;
DELUGE_LOOK_AHEAD_CASES(Blep)
DELUGE_LOOK_AHEAD_CASES(Warp)
DELUGE_LOOK_AHEAD_CASES(Wfm)
DELUGE_LOOK_AHEAD_CASES(Resonator)
#undef DELUGE_LOOK_AHEAD_CASES
template class LookAheadSplitCase<LookAheadVoice::Blep, 2>;
template class LookAheadSplitCase<LookAheadVoice::Blep, 3>;
template class LookAheadSplitCase<LookAheadVoice::Blep, 4>;
template class LookAheadSplitCase<LookAheadVoice::Warp, 2>;
template class LookAheadSplitCase<LookAheadVoice::Warp, 3>;
template class LookAheadSplitCase<LookAheadVoice::Warp, 4>;

} // namespace deluge::bench
