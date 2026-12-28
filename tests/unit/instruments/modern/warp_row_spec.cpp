// The warp engine row: its params are numbered from 0 with defaults in range; its controls are the warp stage's,
// shaper's and filter/amp's blocks for the params and the note, a bank's lanes as one part each; none is in Shared, and
// the amp program it is given (the layer's ENV 1) becomes its settings.

#include "filter_amp_matchers.h"
#include "plugin/types/mod_space.h"
import deluge.serialization.value;

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <tuple>
#include <vector>

#include "support/matchers/value_matchers.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.fp.envelope;
import deluge.dsp.fp.warp;
import deluge.dsp.vector;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.codec;
import deluge.instruments.modern.state;

namespace {

using namespace deluge::instruments::modern::audio::rows;
using namespace deluge::instruments::modern::codec;
using namespace deluge::instruments::modern::state;
constexpr std::size_t kToneBlock = 64;
namespace pool = deluge::instruments::modern::audio::pool;
namespace warp = deluge::dsp::fp::warp;
using deluge::test::filter_amp_is;

[[nodiscard]] std::vector<float> defaults() {
	std::vector<float> v;
	for (const auto& p : WarpRow::params()) {
		v.push_back(p.default_value);
	}
	return v;
}

[[nodiscard]] pool::WarpSound sound() {
	pool::WarpSound s;
	s.osc[0] = {.shape = warp::Shape::SAW,
	            .slots = {pool::WarpSlotSound{.mode = warp::Mode::FM_PHASE, .modulator = pool::Modulator::OtherOsc},
	                      pool::WarpSlotSound{.mode = warp::Mode::FOLD}}};
	s.osc[1] = {.shape = warp::Shape::TRIANGLE};
	return s;
}

void set(std::vector<float>& values, WarpParam p, float v) {
	values[static_cast<uint32_t>(p)] = v;
}

/// One part's warp controls: the bank form over one lane.
[[nodiscard]] pool::WarpPartControls controls_for(std::span<const float> values, const PartInput& part,
                                                  const RowContext& rc) {
	return deluge::instruments::modern::audio::rows::detail::warp_controls<float>(
	    values, std::span<const PartInput, 1>{&part, 1}, rc);
}

/// Whether lane @p l of the bank's @p bank holds one part's @p one, bit for bit: the warp block whole (no padding),
/// the shaper's amount, the filter/amp's fields.
template <class Bank>
[[nodiscard]] bool lane_is(const Bank& bank, std::size_t l, const WarpRow::Blocks& one) {
	const auto same = [&]<class S>(const auto& packed, const S& scalar) {
		const S got = deluge::dsp::get_lane<S>(packed, l);
		return std::memcmp(&got, &scalar, sizeof got) == 0;
	};
	const auto bits = [](float x) { return std::bit_cast<uint32_t>(x); };
	const auto lane = [&](const auto& v) { return bits(v.get(l)); };
	return same(std::get<0>(bank), std::get<0>(one)) && lane(std::get<1>(bank).amount) == bits(std::get<1>(one).amount)
	       && filter_amp_is(std::get<2>(bank), std::get<2>(one), lane);
}

/// How many lanes of an N-lane bank's blocks differ from one part's (SUPER, PW_ASYM, FM phase and fold; notes,
/// transposes, depths, cutoffs and Qs across the lanes).
template <std::size_t N>
[[nodiscard]] std::size_t bank_differs() {
	using PN = deluge::dsp::Pack<float, N>;
	pool::WarpSound s = sound();
	s.osc[1].slots[0] = pool::WarpSlotSound{.mode = warp::Mode::SUPER};
	s.osc[1].slots[1] = pool::WarpSlotSound{.mode = warp::Mode::PW_ASYM};
	const RowContext rc{.sample_rate = 48000.f};
	const WarpRow::Shared shared = WarpRow::shared_for(s, defaults(), rc);
	const std::array<PartInput, 4> all{PartInput{.on = {.note = 36.f}}, PartInput{.on = {.note = 61.f}, .tuning = 0.3f},
	                                   PartInput{.on = {.note = 79.f}},
	                                   PartInput{.on = {.note = 104.f}, .tuning = -2.f}};
	std::array<PartInput, N> parts{};
	std::array<std::vector<float>, N> lanes{};
	for (std::size_t l = 0; l < N; ++l) {
		parts[l] = all[l * (4 / N)];
		lanes[l] = defaults();
		const auto t = static_cast<float>(l * (4 / N)) / 3.f;
		set(lanes[l], WarpParam::Osc2Transpose, -7.f + (19.f * t));
		set(lanes[l], WarpParam::Slot1aDepth, t);
		set(lanes[l], WarpParam::Slot1bDepth, 1.f - t);
		set(lanes[l], WarpParam::Slot2aDepth, 0.2f + (0.5f * t));
		set(lanes[l], WarpParam::Slot2bDepth, 0.9f * t);
		set(lanes[l], WarpParam::Slot2aWet, 1.f - (0.5f * t));
		set(lanes[l], WarpParam::Osc2Level, 0.3f * t);
		set(lanes[l], WarpParam::Cutoff, 200.f + (15000.f * t * t));
		set(lanes[l], WarpParam::Resonance, 0.6f + (20.f * t));
		set(lanes[l], WarpParam::ShaperAmount, t);
		set(lanes[l], WarpParam::LpgLevel, 1.f - (0.5f * t));
		set(lanes[l], WarpParam::LpgColour, 0.2f + (0.6f * t));
		set(lanes[l], WarpParam::LpgDecay, 0.9f * t);
	}
	std::vector<PN> values(lanes[0].size());
	for (std::size_t id = 0; id < values.size(); ++id) {
		for (std::size_t l = 0; l < N; ++l) {
			values[id].set(l, lanes[l][id]);
		}
	}
	WarpRow::BlocksT<PN> bank{};
	WarpRow::controls<PN>(shared, values, std::span<const PartInput, N>{parts}, rc, bank);
	std::size_t differ = 0;
	for (std::size_t l = 0; l < N; ++l) {
		WarpRow::Blocks one{};
		WarpRow::controls<float>(shared, lanes[l], std::span<const PartInput, 1>{&parts[l], 1}, rc, one);
		differ += lane_is(bank, l, one) ? 0 : 1;
	}
	return differ;
}

} // namespace

// clang-format off
describe warp_row("the warp engine row", ${
	it("numbers its params 0 to n-1 with defaults in range", _ {
		uint32_t expected = 0;
		for (const auto& p : WarpRow::params()) {
			expect(p.id.value).to_equal(expected++);
			expect(p.default_value >= p.min && p.default_value <= p.max).to_equal(true);
		}
		expect(expected).to_equal(kWarpParamCount);
	});

	it("builds the amp program it is given into the settings, as fp::Envelope's coefficients", _ {
		const RowContext rc{};
		const auto program = deluge::dsp::fp::adsr(4410.f, 300.f, 0.5f, 900.f, {});
		const auto a = std::get<2>(WarpRow::settings_for(pool::WarpSound{}, program, rc)).program;
		const auto b = deluge::dsp::fp::Envelope::coefficients({.program = program});
		expect(std::memcmp(&a, &b, sizeof a)).to_equal(0);
	});
	it("builds the warp stage's block from its params and the note, at unit gain (velocity comes by the matrix)", _ {
		auto values = defaults();
		set(values, WarpParam::Osc1Level, 0.25f);
		set(values, WarpParam::Slot1aDepth, 0.5f);
		const RowContext rc{};
		const WarpRow::Shared shared = WarpRow::shared_for(sound(), values, rc);
		const PartInput part{.on = {.note = 60.f, .velocity = 0.5f}};
		WarpRow::Blocks blocks{};
		WarpRow::controls<float>(shared, values, std::span<const PartInput, 1>{&part, 1}, rc, blocks);
		const pool::WarpPartControls controls = controls_for(values, part, rc);
		expect(controls.level1).to_equal(0.25f);
		expect(controls.slots[0][0].depth).to_equal(0.5f);
		const auto want = pool::WarpStage::block(std::get<0>(shared), controls);
		expect(std::memcmp(&std::get<0>(blocks), &want, sizeof want)).to_equal(0);
		expect(std::get<2>(blocks).gain).to_equal(1.f);
	});

	it("builds a bank's blocks as one part's in each lane, bit for bit, Poly4 and Poly2", _ {
		expect(bank_differs<4>()).to_equal(std::size_t{0});
		expect(bank_differs<2>()).to_equal(std::size_t{0});
	});

	it("plays A4 at 440 Hz and raises it an octave for a tuning of 12", _ {
		const auto values = defaults();
		const RowContext rc{.sample_rate = 44000.f};
		const auto a4 = controls_for(values, PartInput{.on = {.note = 69.f}}, rc);
		expect(a4.osc[0].frequency).to_equal(0.01f);
		const auto plain = controls_for(values, PartInput{.on = {.note = 60.f}}, rc);
		const auto bent = controls_for(values, PartInput{.on = {.note = 60.f}, .tuning = 12.f}, rc);
		expect(bent.osc[0].frequency).to_be_within(plain.osc[0].frequency * 1e-6f).of(plain.osc[0].frequency * 2.f);
	});

	it("puts osc 2 its transpose above osc 1", _ {
		auto values = defaults();
		set(values, WarpParam::Osc2Transpose, 12.f);
		const auto c = controls_for(values, PartInput{.on = {.note = 60.f}}, RowContext{});
		expect(c.osc[1].frequency).to_be_within(c.osc[0].frequency * 1e-6f).of(c.osc[0].frequency * 2.f);
	});

	it("publishes the shaper amount and the LPG's level, colour and decay as ids 14 to 17", _ {
		const auto params = WarpRow::params();
		expect(kWarpParamCount).to_equal(18U);
		const std::array<std::string_view, 4> names{"shaperAmount", "lpgLevel", "lpgColour", "lpgDecay"};
		const std::array<float, 4> defaults_of{0.f, 1.f, 0.5f, 0.5f};
		for (std::size_t k = 0; k < 4; ++k) {
			const auto& p = params[14 + k];
			expect(p.id.value).to_equal(static_cast<uint32_t>(14 + k));
			expect(std::string_view{p.name}).to_equal(names[k]);
			expect(p.min).to_equal(0.f);
			expect(p.max).to_equal(1.f);
			expect(p.default_value).to_equal(defaults_of[k]);
		}
	});

	it("builds the shaper and filter/amp blocks from its params and the note", _ {
		auto values = defaults();
		set(values, WarpParam::ShaperAmount, 0.3f);
		set(values, WarpParam::LpgLevel, 0.8f);
		set(values, WarpParam::LpgColour, 0.25f);
		set(values, WarpParam::LpgDecay, 0.6f);
		set(values, WarpParam::Cutoff, 1200.f);
		set(values, WarpParam::Resonance, 3.f);
		const RowContext rc{.sample_rate = 48000.f};
		pool::WarpSound lpg = sound();
		lpg.tone.filter_amp = pool::FilterAmpPath::LpgFollow;
		const WarpRow::Shared shared = WarpRow::shared_for(lpg, values, rc);
		const PartInput part{.on = {.note = 60.f}, .tuning = 0.5f};
		WarpRow::Blocks blocks{};
		WarpRow::controls<float>(shared, values, std::span<const PartInput, 1>{&part, 1}, rc, blocks);
		pool::ShaperStage::BlockT<float> shaper{};
		pool::FilterAmpStage::BlockT<float> filter_amp{};
		const float pitch = 440.f * std::exp2((60.5f - 69.f) / 12.f) / 48000.f;
		pool::tone_blocks<float>({.cutoff_hz = 1200.f, .q = 3.f, .shaper_amount = 0.3f, .level = 0.8f, .colour = 0.25f,
		                         .decay = 0.6f, .pitch = pitch},
		                        48000.f, pool::FilterAmpPath::LpgFollow, shaper, filter_amp);
		expect(std::get<1>(blocks).amount).to_equal(shaper.amount);
		const auto bits = [](float x) { return std::bit_cast<uint32_t>(x); };
		expect(filter_amp_is(std::get<2>(blocks), filter_amp, bits)).to_equal(true);
		expect(std::get<2>(blocks).gain).to_equal(1.f);
	});

	it("writes no LPG values on SVF_AMP: no vactrol rates and no pitch each block", _ {
		const RowContext rc{.sample_rate = 48000.f};
		const WarpRow::Shared shared = WarpRow::shared_for(sound(), defaults(), rc);
		const PartInput part{.on = {.note = 60.f}};
		WarpRow::Blocks blocks{};
		const auto values = defaults();
		WarpRow::controls<float>(shared, values, std::span<const PartInput, 1>{&part, 1}, rc, blocks);
		expect(std::get<2>(blocks).short_decay).to_equal(0.f);
		expect(std::get<2>(blocks).decay_tail).to_equal(0.f);
		expect(std::get<2>(blocks).attack).to_equal(0.f);
		expect(std::get<2>(blocks).level).to_equal(0.f);
		expect(std::get<2>(blocks).gain).to_equal(1.f);
	});

	it("builds Shared from the sound's tone", _ {
		pool::WarpSound s = sound();
		s.tone = {.shaper = pool::ShaperKind::Fold, .filter_amp = pool::FilterAmpPath::LpgStrike};
		const WarpRow::Shared shared = WarpRow::shared_for(s, defaults(), RowContext{});
		expect(static_cast<int>(std::get<1>(shared).kind)).to_equal(static_cast<int>(pool::ShaperKind::Fold));
		expect(static_cast<int>(std::get<2>(shared).path)).to_equal(static_cast<int>(pool::FilterAmpPath::LpgStrike));
	});

	it("saves the tone with the sound and reads an old sound as NONE and SVF_AMP", _ {
		const deluge::serialization::Value old = RowCodec<WarpRow>::encode(sound());
		const deluge::serialization::Value* none = nullptr;
		expect(old.find("shaper")).to_equal(none);
		expect(old.find("filterAmp")).to_equal(none);
		pool::WarpSound plain{};
		expect(RowCodec<WarpRow>::decode(old, plain)).to_equal(true);
		expect(static_cast<int>(plain.tone.shaper)).to_equal(static_cast<int>(pool::ShaperKind::None));
		expect(static_cast<int>(plain.tone.filter_amp)).to_equal(static_cast<int>(pool::FilterAmpPath::SvfAmp));
		pool::WarpSound toned = sound();
		toned.tone = {.shaper = pool::ShaperKind::Crush, .filter_amp = pool::FilterAmpPath::LpgFollow};
		pool::WarpSound back{};
		expect(RowCodec<WarpRow>::decode(RowCodec<WarpRow>::encode(toned), back)).to_equal(true);
		expect(static_cast<int>(back.tone.shaper)).to_equal(static_cast<int>(pool::ShaperKind::Crush));
		expect(static_cast<int>(back.tone.filter_amp)).to_equal(static_cast<int>(pool::FilterAmpPath::LpgFollow));
	});

	it("keeps a re-attacked part sounding when its filter/amp path changes, held and released", _ {
		WarpRow::prepare();
		const auto values = defaults();
		const RowContext rc{.sample_rate = 44100.f, .max_block = kToneBlock};
		// A held part switched to FOLLOW re-attacks; a released one switched to STRIKE is struck again; a released one
		// switched to FOLLOW restarts its release from 0, cut over the crossfade, and ends.
		struct Switch {
			bool released;
			pool::FilterAmpPath to;
		};
		for (const Switch sw : {Switch{.released = false, .to = pool::FilterAmpPath::LpgFollow},
		                        Switch{.released = true, .to = pool::FilterAmpPath::LpgStrike},
		                        Switch{.released = true, .to = pool::FilterAmpPath::LpgFollow}}) {
			const bool released = sw.released;
			const bool to_follow = released && sw.to == pool::FilterAmpPath::LpgFollow;
			pool::WarpSound s = sound();
			pool::OwnedPool<WarpRow::Chain, 8, kToneBlock> pool{WarpRow::costs_for(s)};
			WarpRow::Shared shared = WarpRow::shared_for(s, values, rc);
			pool.set_shared(shared);
			pool.set_settings(WarpRow::settings_for(s, deluge::dsp::fp::adsr(400.f, 3000.f, 0.6f, 4000.f, {}), rc));
			const uint32_t voice = pool.note_on({.note = 60.f, .velocity = 1.f}, 1);
			std::vector<float> left(kToneBlock);
			std::vector<float> right(kToneBlock);
			float after = 0.f;
			bool finite = true;
			for (std::size_t b = 0; b < 4000 && (b < 20 || pool.live_parts() > 0); ++b) {
				if (released && b == 3) {
					pool.release(voice);
				}
				if (b == 5) {
					s.tone.filter_amp = sw.to;
					shared = WarpRow::shared_for(s, values, rc);
					pool.set_shared(shared);
				}
				std::fill(left.begin(), left.end(), 0.f);
				std::fill(right.begin(), right.end(), 0.f);
				pool.render_into(
				    kToneBlock,
				    [&](const auto& part, auto& blocks_of) {
					    const PartInput input{.on = part.on};
					    WarpRow::controls<float>(shared, values, std::span<const PartInput, 1>{&input, 1}, rc,
					                             blocks_of);
				    },
				    [](const auto&) { return pool::StereoGain{.left = 1.f, .right = 1.f}; }, std::span{left},
				    std::span{right});
				for (const float y : left) {
					finite = finite && std::isfinite(y);
					if (b > 5 && b <= 15) {
						after = std::max(after, std::fabs(y));
					}
				}
			}
			expect(finite).to_equal(true);
			if (!to_follow) {
				to_be_at_least(expect(after), 1e-3f);
			}
			if (released) {
				expect(pool.live_parts()).to_equal(std::size_t{0});
			}
		}
	});

	it("renders an LPG sound bit for bit with look-ahead on, and a part crossing to one within the bound", _ {
		WarpRow::prepare();
		const auto values = defaults();
		const RowContext rc{.sample_rate = 44100.f, .max_block = kToneBlock};
		using Exact = pool::OwnedPool<WarpRow::Chain, 8, kToneBlock, pool::NoPartState, pool::LookAhead::Off>;
		using Ahead = pool::OwnedPool<WarpRow::Chain, 8, kToneBlock, pool::NoPartState, pool::LookAhead::On>;
		struct Case {
			pool::FilterAmpPath from;
			pool::FilterAmpPath to;
		};
		for (const Case c : {Case{.from = pool::FilterAmpPath::LpgFollow, .to = pool::FilterAmpPath::LpgFollow},
		                     Case{.from = pool::FilterAmpPath::LpgStrike, .to = pool::FilterAmpPath::LpgStrike},
		                     Case{.from = pool::FilterAmpPath::SvfAmp, .to = pool::FilterAmpPath::LpgStrike},
		                     Case{.from = pool::FilterAmpPath::SvfAmp, .to = pool::FilterAmpPath::LpgFollow}}) {
			pool::WarpSound s = sound();
			s.tone.filter_amp = c.from;
			auto exact = std::make_unique<Exact>(WarpRow::costs_for(s));
			auto ahead = std::make_unique<Ahead>(WarpRow::costs_for(s));
			WarpRow::Shared shared = WarpRow::shared_for(s, values, rc);
			const auto settings =
			    WarpRow::settings_for(s, deluge::dsp::fp::adsr(400.f, 3000.f, 0.6f, 4000.f, {}), rc);
			exact->set_shared(shared);
			ahead->set_shared(shared);
			exact->set_settings(settings);
			ahead->set_settings(settings);
			std::ignore = exact->note_on({.note = 60.f, .velocity = 1.f}, 1);
			std::ignore = ahead->note_on({.note = 60.f, .velocity = 1.f}, 1);
			std::size_t differing = 0;
			std::size_t differing_before = 0; // before the crossing: a look-ahead path's must be > 0
			float worst = 0.f;
			const auto render = [&](auto& pool, std::vector<float>& left, std::vector<float>& right) {
				std::fill(left.begin(), left.end(), 0.f);
				std::fill(right.begin(), right.end(), 0.f);
				pool.render_into(
				    kToneBlock,
				    [&](const auto& part, auto& blocks_of) {
					    const PartInput input{.on = part.on};
					    WarpRow::controls<float>(shared, values, std::span<const PartInput, 1>{&input, 1}, rc,
					                             blocks_of);
				    },
				    [](const auto&) { return pool::StereoGain{.left = 1.f, .right = 1.f}; }, std::span{left},
				    std::span{right});
			};
			std::vector<float> el(kToneBlock), er(kToneBlock), al(kToneBlock), ar(kToneBlock);
			for (std::size_t b = 0; b < 40; ++b) {
				if (b == 5 && c.to != c.from) {
					s.tone.filter_amp = c.to;
					shared = WarpRow::shared_for(s, values, rc);
					exact->set_shared(shared);
					ahead->set_shared(shared);
				}
				render(*exact, el, er);
				render(*ahead, al, ar);
				for (std::size_t i = 0; i < kToneBlock; ++i) {
					const bool differs = el[i] != al[i] || er[i] != ar[i];
					differing += differs ? 1 : 0;
					differing_before += (differs && b < 5) ? 1 : 0;
					for (const float d : {std::fabs(el[i] - al[i]), std::fabs(er[i] - ar[i])}) {
						worst = !(d <= worst) ? d : worst; // a NaN wins
					}
				}
			}
			if (c.from == c.to) {
				expect(differing).to_equal(std::size_t{0});
			}
			if (c.from == pool::FilterAmpPath::SvfAmp) {
				expect(differing_before).to_be_greater_than(std::size_t{0}); // it looked ahead before crossing
			}
			expect(worst).to_be_less_than(0x1p-17f);
		}
	});

	it("marks none of its params as Shared's", _ {
		for (const auto& p : WarpRow::params()) {
			expect(WarpRow::shared_param(p.id)).to_equal(false);
		}
	});

	it("declares each param's mod space: the cutoff in octaves, levels as a square law", _ {
		for (const auto& p : WarpRow::params()) {
			const std::string_view n = p.name;
			const bool log = n == "cutoff";
			const bool level = n == "osc1Level" || n == "osc2Level" || n == "noiseLevel";
			const auto want = log ? deluge::plugin::ModSpace::Log
			                      : (level ? deluge::plugin::ModSpace::Level : deluge::plugin::ModSpace::Linear);
			expect(static_cast<int>(p.space)).to_equal(static_cast<int>(want));
			expect(static_cast<int>(p.scope)).to_equal(static_cast<int>(deluge::plugin::ModScope::Part));
			if (log) {
				expect(p.min).to_be_greater_than(0.f);
			}
		}
	});

	it("books its tone chain's measured cost: the chain's own for the default, more for every choice", _ {
		const pool::CostTable sum = pool::CostTable{.mono = 1.f, .poly2 = 2.f, .poly4 = 3.f} + pool::CostTable{.mono = 4.f, .poly2 = 5.f, .poly4 = 6.f};
		expect(sum.mono).to_equal(5.f);
		expect(sum.poly2).to_equal(7.f);
		expect(sum.poly4).to_equal(9.f);
		const pool::CostTable chain = pool::tone_costs(pool::ToneSound{});
		expect(chain.mono).to_equal(pool::kToneChainCosts.mono);
		expect(chain.poly4).to_equal(pool::kToneChainCosts.poly4);
		to_be_at_least(expect(chain.mono), 0.f);
		const pool::CostTable plain = pool::kWarpVoiceCosts;
		for (const auto tone : {pool::ToneSound{.filter_amp = pool::FilterAmpPath::LpgFollow},
		                        pool::ToneSound{.filter_amp = pool::FilterAmpPath::LpgStrike},
		                        pool::ToneSound{.shaper = pool::ShaperKind::Fold},
		                        pool::ToneSound{.shaper = pool::ShaperKind::Fold2},
		                        pool::ToneSound{.shaper = pool::ShaperKind::Parabolic},
		                        pool::ToneSound{.shaper = pool::ShaperKind::Table},
		                        pool::ToneSound{.shaper = pool::ShaperKind::Crush},
		                        pool::ToneSound{.shaper = pool::ShaperKind::Drive}}) {
			pool::WarpSound toned = sound();
			toned.tone = tone;
			const pool::CostTable got = WarpRow::costs_for(toned);
			const pool::CostTable extra = pool::tone_costs(tone);
			expect(extra.mono).to_be_greater_than(chain.mono);
			expect(extra.poly4).to_be_greater_than(chain.poly4);
			expect(got.mono).to_equal(plain.mono + extra.mono);
			expect(got.poly2).to_equal(plain.poly2 + extra.poly2);
			expect(got.poly4).to_equal(plain.poly4 + extra.poly4);
		}
	});

	it("books each width's shaper at the layout kShaperSampleLaned chose, the cheaper of the two", _ {
		for (const auto kind : {pool::ShaperKind::Fold, pool::ShaperKind::Fold2, pool::ShaperKind::Parabolic,
		                        pool::ShaperKind::Table, pool::ShaperKind::Crush, pool::ShaperKind::Drive}) {
			const auto k = static_cast<std::size_t>(kind);
			const pool::CostTable voice = pool::kToneShaperCosts[k];
			const pool::CostTable sample = pool::kToneShaperSampleCosts[k];
			const auto& laned = pool::kShaperSampleLaned[k];
			const pool::CostTable want = pool::kToneChainCosts + pool::CostTable{.mono = laned[0] ? sample.mono : voice.mono,
			                                                                .poly2 = laned[1] ? sample.poly2 : voice.poly2,
			                                                                .poly4 = laned[2] ? sample.poly4 : voice.poly4};
			const pool::CostTable got = pool::tone_costs(pool::ToneSound{.shaper = kind});
			expect(got.mono).to_equal(want.mono);
			expect(got.poly2).to_equal(want.poly2);
			expect(got.poly4).to_equal(want.poly4);
			// The rig's breakover: sample lanes at Mono and Poly2, voice lanes at Poly4, for every kind.
			expect(laned).to_equal(std::array<bool, 3>{true, true, false});
			to_be_at_most(expect(got.mono), (pool::kToneChainCosts + voice).mono);
			to_be_at_most(expect(got.poly2), (pool::kToneChainCosts + voice).poly2);
		}
	});

	it("books the warp sound's costs", _ {
		const pool::CostTable got = WarpRow::costs_for(sound());
		const pool::CostTable voice = pool::warp_costs_for(sound());
		const pool::CostTable tone = pool::tone_costs(sound().tone);
		expect(got.mono).to_equal(voice.mono + tone.mono);
		expect(got.poly4).to_equal(voice.poly4 + tone.poly4);
	});
});
// clang-format on

CPPSPEC_SPEC(warp_row)
