/// @file
/// @brief The effect chain cases' rig, setup and blocks.
/// @details Each block is one home's chain over the block in place: its runtime (effects::FxSection, TrackChain or
/// MasterChain) or the same sequence written out over its components (bench/reference_chains.h), at the settings and
/// inputs its owner would hand it, with the owner's delay working state set up first. The rings and tapes come from the
/// app's allocators and delay arena, as an owner's do.

#include "bench/cases.h"

#include "bench/reference_chains.h"
#include "definitions_cxx.hpp"
#include "effects/fx_section.h"
#include "effects/master_chain.h"
#include "effects/track_chain.h"
#include "model/mod_controllable/delay_arena_app.h"
#include "model/mod_controllable/mod_fx_allocator.h"
#include "processing/render_scratch.h"
#include "util/synth_noise.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <tuple>

namespace deluge::bench {

namespace {

/// Unity post-FX and post-reverb volume, Q27.
constexpr dsp::Q<27> kVolume = dsp::Q<27>::one();
/// The playback handler's tick inverse near 120 bpm; the delay is unsynced, so only its start reads it.
constexpr uint32_t kTickInverse = 18'700'000;

/// @brief What every effect chain case renders with: the home's chain, its settings, the work block and the reverb
/// send. The cases run one after another, so they share it; each case's setup makes its chain anew.
struct FxChainRig {
	std::optional<effects::FxSection> sound;
	std::optional<effects::TrackChain> clip;
	std::optional<effects::MasterChain> master;
	effects::EffectStates settings{};
	dsp::Buffer<StereoSample> work{};                         ///< The lanes output's first n frames, in place.
	std::array<dsp::Q<31>, SSI_TX_BUFFER_NUM_SAMPLES> send{}; ///< The reverb send, cleared each block.
};

FxChainRig rig{};

/// @return The settings every case's owner holds: the chorus, a digital delay, the compressor's knobs, the default
/// filter modes and some saturation.
effects::EffectStates chain_settings() {
	effects::EffectStates s;
	s.saturation.clipping_amount = 3;
	s.mod_fx.type = ModFxType::Chorus;
	s.delay = {.ping_pong = true,
	           .type = effects::DelayType::Digital,
	           .sync_type = plugin::SyncType::Even,
	           .sync_level = plugin::SyncLevel::None};
	// the bench case's compressor, as stored words
	s.compressor = {.attack = deluge::dsp::Q<31>::from_raw(10 << 24),
	                .release = deluge::dsp::Q<31>::from_raw(20 << 24),
	                .threshold = deluge::dsp::Q<31>::from_raw(0x30000000),
	                .ratio = deluge::dsp::Q<31>::from_raw(64 << 24),
	                .sidechain_hpf = deluge::dsp::Q<31>::from_raw(0),
	                .blend = deluge::dsp::Q<31>::from_raw(0x7FFFFFFF)};
	return s;
}

/// @brief Gives @p core's delay tapes back, as an owner's teardown does.
void release(effects::ChainCore& core) {
	effects::DelayChange off = core.delay().prepare(effects::DelayType::Off);
	core.delay().commit(effects::DelayType::Off, off);
	core.delay().finish(off);
}

/// @brief The hand-overs an owner makes when its settings take effect: the mod FX's ring, the granular's blocks (none,
/// for the rig's chorus) and the delay's slot.
void hand_over(effects::ChainCore& core) {
	effects::CoreChange change = core.prepare(rig.settings);
	core.commit(rig.settings, change);
	core.finish(change);
}

/// @return The mod FX, EQ and delay inputs, the delay's working state set up on @p core's delay as an owner sets it
/// up each block.
effects::FxInputs fx_inputs(effects::ChainCore& core, dsp::Q<31> grain_send) {
	// The neutral rate's Q24 word and a feedback word, as an owner's params give them.
	const effects::Delay::State delay = core.delay().begin_block(
	    dsp::Q<24>::from_raw(16777216), dsp::Q<31>::from_raw(0x30000000), rig.settings.delay, kTickInverse, true);
	return {
	    .settings = &rig.settings,
	    .mod_fx_type = rig.settings.mod_fx.type,
	    .mod_fx_rate = dsp::UQ<32>::from_raw(0x00800000),
	    .mod_fx_depth = dsp::q<31>(0.25),
	    .mod_fx_offset = dsp::q<31>(0x1p-4),
	    .mod_fx_feedback = dsp::q<31>(0.125),
	    .eq = {.bass = dsp::q<31>(0.25),
	           .treble = dsp::q<31>(-0.125),
	           .bass_frequency = dsp::q<31>(0.125),
	           .treble_frequency = dsp::q<31>(-0.125)},
	    .delay = delay,
	    .stereo = true,
	    .grain_send = grain_send,
	    .noise = &deluge::synth_noise,
	};
}

constexpr effects::BitcrushParams kBitcrush{.bitcrush = dsp::q<31>(-0.5), .sample_rate_reduction = dsp::q<31>(-0.5)};

/// @return The filter params a host chain reads: a low-pass and a high-pass both running.
effects::FilterParams filter_params() {
	return {
	    .lpf_frequency = dsp::q<31>(0.375),
	    .lpf_resonance = dsp::q<29>(0.5),
	    .lpf_morph = {},
	    .hpf_frequency = dsp::q<31>(0x1p-5),
	    .hpf_resonance = dsp::q<29>(0.25),
	    .hpf_morph = {},
	    .lpf_frequency_param = dsp::q<31>(0.375),
	    .lpf_morph_param = effects::kMorphMinimum,
	    .hpf_frequency_param = dsp::q<31>(-0.5),
	    .hpf_morph_param = effects::kMorphMinimum,
	    .allow_oversampling = true,
	};
}

/// @brief The rig's chains given back and gone.
void clear() {
	if (rig.sound.has_value()) {
		release(rig.sound->core());
		rig.sound.reset();
	}
	if (rig.clip.has_value()) {
		release(rig.clip->core());
		rig.clip.reset();
	}
	if (rig.master.has_value()) {
		release(rig.master->core());
		rig.master.reset();
	}
}

void sound_block(bool reference) {
	effects::FxSection& section = *rig.sound;
	const effects::FxSectionInputs in{
	    .fx = fx_inputs(section.core(), dsp::q<31>(0.03125)),
	    .bitcrush = kBitcrush,
	    .post_fx_volume = kVolume,
	    .post_reverb_volume = kVolume,
	    .reverb_send = dsp::q<31>(0.0625),
	    .sound = true,
	    .compressor_threshold = dsp::q<31>(0.5),
	    .stutter = nullptr,
	    .stutter_rate = 0,
	};
	const effects::ReverbSend send{rig.send.data(), rig.work.size()};
	if (reference) {
		std::ignore = chain_reference::sound(section.core(), in, rig.work, send);
	}
	else {
		std::ignore = section.process(rig.work, in, send);
	}
}

void clip_block(bool reference) {
	effects::TrackChain& chain = *rig.clip;
	const effects::TrackChainInputs in{
	    .fx = fx_inputs(chain.core(), dsp::q<31>(0.0625)),
	    .bitcrush = kBitcrush,
	    .filter = filter_params(),
	    .filter_scratch = render::filter_scratch(),
	    .volume_post_fx = kVolume,
	    .reverb_send = dsp::q<31>(0.0625),
	    .pan = dsp::q<31>(0.125),
	    .sidechain_on = false,
	    .sidechain_hit = dsp::Q<31>{},
	    .sidechain_shape = dsp::Q<31>{},
	    .sidechain_depth = dsp::Q<29>{},
	    .tick_inverse = kTickInverse,
	    .post_reverb_volume_neutral = kVolume,
	    .compressor_threshold = dsp::q<31>(0.5),
	    .stutter = nullptr,
	    .stutter_rate = 0,
	};
	const effects::ReverbSend send{rig.send.data(), rig.work.size()};
	auto tap = [](std::span<const StereoSample> /*block*/) {};
	if (reference) {
		std::ignore =
		    chain_reference::clip(chain.core(), chain.filter(), chain.saturation(), in, rig.work, true, send, tap);
	}
	else {
		effects::TrackBlock levels = chain.begin_block(in, rig.work.size());
		std::ignore = chain.process(rig.work, in, levels, true, send, tap);
	}
}

void master_block(bool reference) {
	effects::MasterChain& chain = *rig.master;
	const effects::MasterChainInputs in{
	    .fx = fx_inputs(chain.core(), dsp::q<31>(0.015625)),
	    .volume_post_fx = kVolume,
	    .post_reverb_volume = kVolume,
	    .reverb_send = dsp::q<31>(0.0625),
	};
	const effects::MasterPostInputs post{
	    .filter = filter_params(),
	    .filter_scratch = render::filter_scratch(),
	    .noise = &deluge::synth_noise,
	    .bitcrush = kBitcrush,
	    .master_volume = effects::kMasterVolume,
	    .do_pan = false,
	    .pan_l = dsp::Q<30>{},
	    .pan_r = dsp::Q<30>{},
	    .song_volume = dsp::q<27>(8.0),
	    .stutter = nullptr,
	    .stutter_rate = 0,
	};
	const effects::ReverbSend send{rig.send.data(), rig.work.size()};
	auto between = [&](bool /*sent*/) -> std::optional<effects::MasterPostInputs> { return post; };
	if (reference) {
		std::ignore = chain_reference::master(chain.core(), chain.filter(), in, rig.work, send, between);
	}
	else {
		std::ignore = chain.render(rig.work, in, send, between);
	}
}

} // namespace

void FxChainCase::setup(std::size_t n) {
	clear();
	rig.settings = chain_settings();
	switch (config_.home) {
	case FxChainHome::SOUND:
		rig.sound.emplace(model::kModFxRingAllocator, model::kGranularAllocator, model::delayArena());
		hand_over(rig.sound->core());
		break;
	case FxChainHome::CLIP:
		rig.clip.emplace(model::kModFxRingAllocator, model::kGranularAllocator, model::delayArena(), kVolume);
		hand_over(rig.clip->core());
		break;
	case FxChainHome::MASTER:
		rig.master.emplace(model::kModFxRingAllocator, model::kGranularAllocator, model::delayArena());
		hand_over(rig.master->core());
		break;
	}
	fill_compressor_input();
	const FrameSpans<StereoSample> spans = stereo_frame_spans(n);
	rig.work = spans.out;
	std::ranges::copy(spans.in, rig.work.begin());
}

void FxChainCase::block(std::size_t /*n*/) {
	std::ranges::fill(rig.send, dsp::Q<31>{});
	switch (config_.home) {
	case FxChainHome::SOUND:
		sound_block(config_.reference);
		break;
	case FxChainHome::CLIP:
		clip_block(config_.reference);
		break;
	case FxChainHome::MASTER:
		master_block(config_.reference);
		break;
	}
}

} // namespace deluge::bench
