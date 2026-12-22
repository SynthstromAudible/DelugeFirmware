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
#include "processing/dx7/dx_voice_adapter.h"
#include "board_config.h" // CACHE_LINE_SIZE
#include "dsp/fixed/dx7/graph.h"
#include "dsp/fixed/dx7/lfo.h"
#include "dsp/fixed/noise/cong.h"
#include "processing/dx7/dx_engine.h"
#include "processing/dx7/dx_patch.h"
#include "util/synth_noise.h"
import std.compat;
import deluge.dsp.core;

namespace deluge::dsp {

namespace {

using PoolVoice = fixed::dx7::Voice<fixed::Cong>;

/// @brief The voice's settings: @p patch's bytes as its voices read them (DxPatch::voiceParams, clamped to the engine's
/// ranges), the note and the engine's tables.
PoolVoice::Settings settings_of(const DxPatch& patch, int midinote, int velocity) {
	return PoolVoice::Settings{.patch = &patch.voiceParams,
	                           .midinote = midinote,
	                           .velocity = velocity,
	                           .random_detune = patch.random_detune,
	                           .engine = patch.engine,
	                           .tables = &getDxEngine()->tables};
}

} // namespace

bool DxVoiceAdapter::note_on(void* patch, int midinote, int velocity) {
	// No patch when the DX engine or the patch could not be allocated: the voice does not sound
	if (patch == nullptr) {
		return false;
	}
	if (voice_ == nullptr) { // We might actually already have one, and just be restarting this voice
		voice_ = getDxEngine()->solicitDxVoice();
		if (voice_ == nullptr) {
			return false;
		}
	}
	patch_ = static_cast<DxPatch*>(patch);
	midinote_ = midinote;
	velocity_ = velocity;
	patch_->refreshVoiceParams();
	const PoolVoice::Settings s = settings_of(*patch_, midinote_, velocity_);
	voice_->start(s, deluge::synth_noise);
	if (PoolVoice::key_sync_lfo(s)) {
		patch_->lfo.on<&fixed::dx7::Lfo::key_sync>();
	}
	return true;
}

void DxVoiceAdapter::unassign() {
	if (voice_ != nullptr) {
		getDxEngine()->dxVoiceUnassigned(voice_);
		voice_ = nullptr;
	}
	patch_ = nullptr;
}

void DxVoiceAdapter::op_levels(std::span<float, 6> out) const {
	for (std::size_t k = 0; k < out.size(); ++k) {
		// The voice keeps its ops in the patch's order, op 6 first
		out[k] = voice_ != nullptr ? voice_->op_level(out.size() - 1 - k) : std::numeric_limits<float>::quiet_NaN();
	}
}

void DxVoiceAdapter::keyup() {
	if (voice_ != nullptr) {
		voice_->release(settings_of(*patch_, midinote_, velocity_));
	}
}

std::span<const Q<24>> DxVoiceAdapter::render(int32_t numSamples, uint32_t phaseIncrement, int32_t ampModParam,
                                              bool patchChanged, int midinote) {
	// kMaxBlock samples, 16-byte aligned at least: the device's NEON kernel writes past the block (Graph::render_block)
	static Q<24> uniBuf[fixed::dx7::kMaxBlock] __attribute__((aligned(CACHE_LINE_SIZE)));
	static_assert(CACHE_LINE_SIZE % 16 == 0);
	std::fill(std::begin(uniBuf), std::end(uniBuf), Q<24>{});

	// TODO: 1. use existing int log function?
	//       2. going from phase to logs (and then the voice's frequency table turning those logs into phase again) is
	//         a round trip: take our phase increments directly?
	// The float log2 of the phase increment as Q24 octaves, less 32 − log2(44100) (16.57): the log2 of the frequency in
	// Hz, the voice's log frequency
	const Q<24> base_pitch = sub_wrap(from_float<24>(log2f(phaseIncrement)), q<24>(278023814.0 / 16777216.0));

	midinote_ = midinote;
	if (patchChanged) {
		patch_->refreshVoiceParams();
	}
	const PoolVoice::Settings s = settings_of(*patch_, midinote_, velocity_);
	const PoolVoice::BlockInputs in{.base_pitch = base_pitch,
	                                .lfo_value = patch_->lfo_value,
	                                .eg_mod = patch_->eg_mod,
	                                .amp_mod = ampModParam >> 13};
	if (patchChanged) {
		voice_->retune(s);
	}
	const auto n = static_cast<std::size_t>(numSamples);
	if (!voice_->render_block(s, std::span<Q<24>>{uniBuf, n}, in, getDxEngine()->buses())) {
		return {}; // voice has ended
	}
	return std::span<const Q<24>>{uniBuf, n};
}

} // namespace deluge::dsp
