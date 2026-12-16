// The float instrument in the host's budget: it books each note at its marginal cost, rates its voices as the
// legacy voice rates itself, fades the voice a cull takes, and is culled by another instrument's admission.

#include "dsp/float/warp/warp_osc.h"
#include "instruments/float/float_instrument.h"
#include "instruments/float/rows/warp_row.h"
#include "instruments/float/rows/wfm_row.h"
#include "plugin/clap/ext/budget.h"

#include "plugin/events.h"
#include "plugin/types/cull_kind.h"
#include "synth/pool/bank_shapes.h"
#include "synth/pool/warp_voice.h"
#include "synth/pool/wfm_topology.h"
#include "synth/pool/wfm_voice.h"
#include "test_clap_host.h"
#include "test_host.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <tuple>
#include <vector>

#include <cppspec.hpp>

namespace {

using namespace spec_float;
namespace sfp = deluge::synth::fp;
namespace warp = deluge::dsp::fp::warp;

[[nodiscard]] Direct::State saw_state() {
	Direct::State s;
	sfp::WarpSound sound;
	sound.osc[0].shape = warp::Shape::SAW;
	s.layers[0].engine = sound;
	return s;
}

[[nodiscard]] plugin::Event note_on(plugin::NoteId id, int16_t key) {
	return {.offset = 0, .body = plugin::NoteOn{.note_id = id, .key = key}};
}

/// The legacy scale's rating for a voice of this instrument's priority (MEDIUM), @p count voices, @p released, started
/// at @p order.
[[nodiscard]] uint32_t rating(uint32_t count, bool released, uint32_t order) {
	return (2U << 30) + (count << 27) + ((released ? 4U : 3U) << 24) + ((0U - order) & 0xFFFFFFU);
}

/// The saw sound's bank costs: the warp voice's with its tone chain's (NONE, SVF_AMP).
[[nodiscard]] sfp::CostTable costs() {
	return WarpRow::costs_for(sfp::WarpSound{});
}

} // namespace

// clang-format off
describe float_budget("the float instrument in the host's budget", ${
	it("asks the host for each note at its marginal cost, directly and through CLAP", _ {
		const auto want1 = static_cast<uint32_t>((costs().mono * static_cast<float>(kBlock)) + 3200.f);
		const auto want2 = static_cast<uint32_t>(((costs().poly2 - costs().mono) * static_cast<float>(kBlock)) + 3200.f);
		Script s;
		s[0] = {note_on(1, 60), note_on(2, 64)};
		DirectRig direct{saw_state()};
		std::ignore = run(direct, s, 1);
		expect(direct.host.admitted.size()).to_equal(std::size_t{2});
		expect(direct.host.admitted[0]).to_equal(want1);
		// The second note is booked before the first is admitted: committed parts count the waiting one.
		expect(direct.host.admitted[1]).to_equal(want2);
		ClapRig clap{saw_state()};
		std::ignore = run(clap, s, 1);
		expect(clap.host.admitted.size()).to_equal(std::size_t{2});
		expect(clap.host.admitted[0]).to_equal(want1);
		expect(clap.host.admitted[1]).to_equal(want2);
	});

	it("rates a released voice above a held one, and fades the one it rates", _ {
		DirectRig rig{saw_state()};
		Script s;
		s[0] = {note_on(1, 60), note_on(2, 62), note_on(3, 64)};
		s[1] = {{.offset = 0, .body = plugin::NoteOff{.note_id = 2}}};
		std::ignore = run(rig, s, 2);
		expect(rig.inst.voice_count()).to_equal(3U);
		// Notes 1, 2, 3 started at clock ticks 1, 2, 3.
		expect(rig.inst.cull_rating(false).value_or(0)).to_equal(rating(3, true, 2));
		rig.inst.cull(plugin::CullKind::SpeedUp);
		expect(rig.inst.voice_count()).to_equal(2U);
		const Run after = run(rig, {}, 2);
		expect(after.ends.size()).to_equal(std::size_t{1});
		expect(after.ends[0].note_id).to_equal(2);
		// Of two held voices the older goes first.
		expect(rig.inst.cull_rating(false).value_or(0)).to_equal(rating(2, false, 1));
	});

	it("is culled by another instrument's admission, directly", _ {
		DirectRig a{saw_state()};
		DirectRig b{saw_state()};
		const auto one = static_cast<uint32_t>((costs().mono * static_cast<float>(kBlock)) + 3200.f);
		for (TestHost* h : {&a.host, &b.host}) {
			h->mode = spec_clap::BudgetMode::CAPACITY;
			h->capacity = one;
		}
		// The hosts stand for one host: each culls through both instruments.
		const auto participants = std::vector<TestHost::Participant>{
		    {.rating = [&] { return a.inst.cull_rating(false); }, .cull = [&] { a.inst.cull(plugin::CullKind::FastRelease); }},
		    {.rating = [&] { return b.inst.cull_rating(false); }, .cull = [&] { b.inst.cull(plugin::CullKind::FastRelease); }}};
		a.host.participants = participants;
		b.host.participants = participants;
		Script s;
		s[0] = {note_on(1, 60)};
		const Run first = run(a, s, 1);
		b.host.booked = a.host.booked;
		std::ignore = run(b, s, 1);
		const Run after = run(a, {}, 2);
		expect(first.ends.size()).to_equal(std::size_t{0});
		expect(after.ends.size()).to_equal(std::size_t{1});
		expect(b.inst.voice_count()).to_equal(1U);
	});

	it("is culled by another instrument's admission, through CLAP's budget extension", _ {
		ClapRig a{saw_state()};
		ClapRig b{saw_state()};
		const auto one = static_cast<uint32_t>((costs().mono * static_cast<float>(kBlock)) + 3200.f);
		std::vector<spec_clap::Participant> participants{{a.hosted->plugin(), a.hosted->budget()},
		                                                 {b.hosted->plugin(), b.hosted->budget()}};
		for (spec_clap::TestClapHost* h : {&a.host, &b.host}) {
			h->mode = spec_clap::BudgetMode::CAPACITY;
			h->capacity = one;
			h->participants = participants;
		}
		Script s;
		s[0] = {note_on(1, 60)};
		std::ignore = run(a, s, 1);
		b.host.booked = a.host.booked;
		std::ignore = run(b, s, 1);
		const Run after = run(a, {}, 2);
		expect(after.ends.size()).to_equal(std::size_t{1});
	});

	it("chokes a note with a one-block fade", _ {
		DirectRig rig{saw_state()};
		Script s;
		s[0] = {note_on(1, 60)};
		s[3] = {{.offset = 0, .body = plugin::NoteChoke{.note_id = 1}}};
		const Run r = run(rig, s, 6);
		const float held = peak(r.left, 2 * kBlock, 3 * kBlock);
		expect(std::abs(r.left[(4 * kBlock) - 1])).to_be_less_than(held * 0.01f);
		expect(r.ends.size()).to_equal(std::size_t{1});
		expect(r.end_blocks[0]).to_equal(std::size_t{4});
		expect(peak(r.left, 4 * kBlock, 6 * kBlock)).to_equal(0.f);
	});

	it("books a wfm layer by its active operators' classes and rate", _ {
		// Six moving operators at 2× book more than two held ones at 1×; each note at its marginal cost
		sfp::WfmSound six;
		for (std::size_t k = 0; k < sfp::kWfmOps; ++k) {
			six.ops[k].on = true;
			six.ops[k].shape = sfp::WfmShape::Wavetable;
			six.position_cells[(k + 1) % sfp::kWfmOps][k] = true;
		}
		sfp::WfmSound two;
		two.phase_cells = {};
		expect(WfmRow::costs_for(six).poly4).to_be_greater_than(WfmRow::costs_for(two).poly4);
		expect(sfp::kWfmBaseCosts.mono).to_be_greater_than(0.f);
		expect(sfp::kWfmBase2xCosts.mono).to_be_greater_than(sfp::kWfmBaseCosts.mono);
		WarpWfm::State st;
		st.layers[0].engine = six;
		WfmRig rig{st};
		Script s;
		s[0] = {note_on(1, 60)};
		std::ignore = run(rig, s, 1);
		const sfp::CostTable c = WfmRow::costs_for(six);
		expect(rig.host.admitted.back()).to_equal(static_cast<uint32_t>((c.mono * static_cast<float>(kBlock)) + 3200.f));
	});

	it("rates nothing when silent", _ {
		DirectRig rig{saw_state()};
		expect(rig.inst.cull_rating(false).has_value()).to_equal(false);
		expect(rig.inst.voice_count()).to_equal(0U);
	});
});
// clang-format on

CPPSPEC_SPEC(float_budget)
