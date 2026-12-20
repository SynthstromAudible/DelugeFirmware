#include "synth/modulation/lfo.h"
#include "dsp/core/fixed_point_names.h"
#include "synth/modulation/lfo_state.h"
#include "synth/types/lfo_type.h"

namespace {
using deluge::dsp::UQ;

UQ<32> get_lfo_initial_phase_for_negative_extreme(deluge::synth::LFOType wave_type) {
	switch (wave_type) {
	case deluge::synth::LFOType::Saw:
		return deluge::dsp::uq<32>(0.5); // half a cycle

	case deluge::synth::LFOType::Sine:
		return deluge::dsp::uq<32>(0.75); // three quarters of a cycle

	default:
		// This is actually positive extreme for square wave.
		// It is not entirely clear if that should be changed.
		return UQ<32>{};
	}
}

UQ<32> get_lfo_initial_phase_for_zero(deluge::synth::LFOType wave_type) {
	switch (wave_type) {
	case deluge::synth::LFOType::Triangle:
		return deluge::dsp::uq<32>(0.25); // a quarter of a cycle

	default:
		return UQ<32>{};
	}
}
} // namespace

void LFO::emplace_wave(deluge::synth::LFOType type) {
	// Force a fresh wave of the requested type — its accumulators (hold/target/speed) start zeroed.
	// Order mirrors the LFOType enum so wave_.index() == static_cast<size_t>(type).
	switch (type) {
	case deluge::synth::LFOType::Sine:
		wave_.emplace<lfo_wave::Sine>();
		break;
	case deluge::synth::LFOType::Triangle:
		wave_.emplace<lfo_wave::Triangle>();
		break;
	case deluge::synth::LFOType::Square:
		wave_.emplace<lfo_wave::Square>();
		break;
	case deluge::synth::LFOType::Saw:
		wave_.emplace<lfo_wave::Saw>();
		break;
	case deluge::synth::LFOType::SampleAndHold:
		wave_.emplace<lfo_wave::SampleHold>();
		break;
	case deluge::synth::LFOType::RandomWalk:
		wave_.emplace<lfo_wave::RandomWalk>();
		break;
	case deluge::synth::LFOType::Warbler:
		wave_.emplace<lfo_wave::Warbler>();
		break;
	}
}

// LFO2 always starts from the negative extreme (it triggers per note-on), but LFO1
// has historically waveform-specific behaviour when synced.

void LFO::set_local_initial_phase(const deluge::synth::LfoState& config) {
	emplace_wave(config.shape); // fresh wave → accumulators zeroed (matches a per-note-on reset)
	phase_ = get_lfo_initial_phase_for_negative_extreme(config.shape);
}

void LFO::set_global_initial_phase(const deluge::synth::LfoState& config, bool reset_state) {
	// Clock re-syncs call this repeatedly during playback, so they only realign the phase: the random waveforms
	// keep their held value and filter state. Playback start resets that state too.
	if (reset_state) {
		emplace_wave(config.shape);
	}
	else {
		select_wave(config.shape);
	}
	if (config.shape == deluge::synth::LFOType::Sine || config.shape == deluge::synth::LFOType::Triangle) {
		phase_ = get_lfo_initial_phase_for_zero(config.shape);
	}
	else {
		phase_ = get_lfo_initial_phase_for_negative_extreme(config.shape);
	}
}
