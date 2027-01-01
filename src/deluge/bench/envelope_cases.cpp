
/// @file
/// @brief The synth envelope's bench cases.

#include "bench/cases.h"
#include "memory/heaps.h"

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.audio.modulation;
import deluge.instruments.classic.state;

namespace deluge::bench {

namespace {

using dsp::Q;
using dsp::UQ;
using instruments::classic::audio::modulation::AttackStart;
using instruments::classic::audio::modulation::Envelope;

/// A stage of 131,072 samples: longer than a run.
constexpr UQ<23> kRate = UQ<23>::from_raw(64); // Raw: steps a sample
constexpr Q<31> kSustain = dsp::q<31>(0.5);

constexpr std::size_t kMaxEnvelopes = 64;
using Envelopes = std::array<Envelope, kMaxEnvelopes>;

std::array<Q<31>, kMaxEnvelopes> levels; ///< Where a block leaves its levels.

/// Built once, in the app's fast heap, where voices live.
Envelopes& envelopes() {
	static Envelopes* made = new (memory::alloc_fast(sizeof(Envelopes), alignof(Envelopes))) Envelopes{};
	return *made;
}

/// The settings of a case's envelopes.
constexpr instruments::classic::state::EnvelopeState state_of(EnvelopeKind kind) {
	switch (kind) {
	case EnvelopeKind::HOLD:
		return {.mode = instruments::classic::state::EnvelopeMode::Ahd};
	case EnvelopeKind::SLEW:
		return {.mode = instruments::classic::state::EnvelopeMode::Ar};
	default:
		return {};
	}
}

[[gnu::noinline]] Q<31> render(Envelope& e, std::size_t n, const instruments::classic::state::EnvelopeState& state,
                               UQ<23> decay = kRate) {
	return e
	    .render(static_cast<uint32_t>(n),
	            {.attack = kRate, .decay = decay, .release = kRate, .sustain = kSustain, .shape = state})
	    .level;
}

} // namespace

void EnvelopeCase::setup(std::size_t n) {
	const instruments::classic::state::EnvelopeState state = state_of(kind_);
	for (std::size_t i = 0; i < count_; ++i) {
		Envelope& e = envelopes()[i];
		std::ignore = e.start({
		    .attack = kind_ != EnvelopeKind::ATTACK ? AttackStart::SkipToDecay : AttackStart::Attack,
		    .sustain = kSustain,
		    .shape = state,
		});
		if (kind_ == EnvelopeKind::SUSTAIN) {
			(void)render(e, n, state, UQ<23>::one()); // the decay ends in this block
		}
		else if (kind_ == EnvelopeKind::RELEASE) {
			(void)render(e, n, state);
			std::ignore = e.release();
		}
	}
}

void EnvelopeCase::block(std::size_t n) {
	const instruments::classic::state::EnvelopeState state = state_of(kind_);
	for (std::size_t i = 0; i < count_; ++i) {
		levels[i] = render(envelopes()[i], n, state);
	}
}

} // namespace deluge::bench
