#include "effects/compressor.h"

#include "effects/state.h"
#include "support/printers/compressor_knobs_printer.h"

#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.dynamics;

using namespace deluge::effects;
using deluge::dsp::fixed::compressor_attack_ms;
using deluge::dsp::fixed::compressor_release_ms;

namespace {

/// A state whose every knob differs from its default and from each other.
constexpr CompressorState kState{
    .attack = deluge::dsp::Q<31>::from_raw(1 << 30),
    .release = deluge::dsp::Q<31>::from_raw(3 << 28),
    .threshold = deluge::dsp::Q<31>::from_raw(5 << 26),
    .ratio = deluge::dsp::Q<31>::from_raw(7 << 24),
    .sidechain_hpf = deluge::dsp::Q<31>::from_raw(9 << 22),
    .blend = deluge::dsp::Q<31>::from_raw(11 << 20),
};

} // namespace

// clang-format off
describe compressor("an owner's compressor on the DSP library compressor", ${
	it("carries each knob across", _ {
		constexpr deluge::dsp::fixed::CompressorKnobs knobs = compressor_knobs(kState);
		expect(knobs.attack.raw()).to_equal(1 << 30);
		expect(knobs.release.raw()).to_equal(3 << 28);
		expect(knobs.threshold.raw()).to_equal(5 << 26);
		expect(knobs.ratio.raw()).to_equal(7 << 24);
		expect(knobs.sidechain_hpf.raw()).to_equal(9 << 22);
		expect(knobs.blend.raw()).to_equal(11 << 20);
	});
	it("carries the defaults across as the DSP library compressor's own", _ {
		expect(compressor_knobs(CompressorState{})).to_equal(deluge::dsp::fixed::CompressorKnobs{});
	});
	it("takes the state's time constants and threshold", _ {
		Compressor c;
		c.configure(kState);
		expect(c.dsp().attack_ms()).to_equal(compressor_attack_ms(deluge::dsp::Q<31>::from_raw(1 << 30)));
		expect(c.dsp().release_ms()).to_equal(compressor_release_ms(deluge::dsp::Q<31>::from_raw(3 << 28)));
		expect(c.dsp().threshold().raw()).to_equal(5 << 26);
	});
	it("leaves a configured compressor unchanged on an equal state", _ {
		Compressor c;
		c.configure(kState);
		c.dsp().set_threshold(deluge::dsp::Q<31>::from_raw(1 << 29)); // an owner's threshold param, set after configure
		c.configure(kState);
		expect(c.dsp().attack_ms()).to_equal(compressor_attack_ms(deluge::dsp::Q<31>::from_raw(1 << 30)));
		expect(c.dsp().release_ms()).to_equal(compressor_release_ms(deluge::dsp::Q<31>::from_raw(3 << 28)));
		expect(c.dsp().threshold().raw()).to_equal(1 << 29);
	});
	it("follows a changed attack", _ {
		Compressor c;
		c.configure(kState);
		CompressorState faster = kState;
		faster.attack = deluge::dsp::Q<31>::from_raw(1 << 26);
		c.configure(faster);
		expect(c.dsp().attack_ms()).to_equal(compressor_attack_ms(deluge::dsp::Q<31>::from_raw(1 << 26)));
		expect(c.dsp().attack_ms()).not_().to_equal(compressor_attack_ms(deluge::dsp::Q<31>::from_raw(1 << 30)));
		expect(c.dsp().release_ms()).to_equal(compressor_release_ms(deluge::dsp::Q<31>::from_raw(3 << 28)));
	});
});

CPPSPEC_SPEC(compressor)
