// clang-format off
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"

#include <cstdint>
#include <variant>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::base::notify;

namespace {
std::vector<OutcomeKind> g_hosted;
void host(const Outcome& o) { g_hosted.push_back(o.kind); }
} // namespace

describe outcome_queue("notify::OutcomeQueue", $ {
	it("pops in raise order with the payload intact", _ {
		OutcomeQueue q;
		expect(q.raise({OutcomeKind::LoadBegan, DocumentOutcome{Document::Song, 0}})).to_be_true();
		expect(q.raise({OutcomeKind::LoadEnded, DocumentOutcome{Document::Song, 7}})).to_be_true();
		Outcome out{};
		expect(q.pop(out)).to_be_true();
		expect(out.kind).to_equal(OutcomeKind::LoadBegan);
		expect(q.pop(out)).to_be_true();
		expect(int(std::get<DocumentOutcome>(out.payload).error_code)).to_equal(7);
		expect(q.pop(out)).to_be_false();
	});

	it("overwrites the oldest when full and says so", _ {
		OutcomeQueue q;
		for (size_t i = 0; i < kOutcomeCapacity; i++) {
			expect(q.raise({OutcomeKind::SongWillBegin, LoopsOutcome{int32_t(i)}})).to_be_true();
		}
		expect(q.raise({OutcomeKind::SongWillBegin, LoopsOutcome{99}})).to_be_false();
		expect(q.size()).to_equal(kOutcomeCapacity);
		Outcome out{};
		expect(q.pop(out)).to_be_true();
		expect(std::get<LoopsOutcome>(out.payload).loops_remaining).to_equal(1);
	});

	it("notes working from the Began kinds until an Ended kind", _ {
		OutcomeQueue q;
		expect(q.working_up()).to_be_false();
		(void)q.raise({OutcomeKind::SaveBegan, DocumentOutcome{Document::Song, 0}});
		expect(q.working_up()).to_be_true();
		(void)q.raise({OutcomeKind::SaveEnded, DocumentOutcome{Document::Song, 0}});
		expect(q.working_up()).to_be_false();
		(void)q.raise({OutcomeKind::ImportBegan, DocumentOutcome{Document::Folder, 0}});
		(void)q.raise({OutcomeKind::SongWillBegin, LoopsOutcome{0}});
		expect(q.working_up()).to_be_false();
	});

	it("hands each raise to the host before the ring, in order", _ {
		g_hosted.clear();
		set_outcome_host(&host);
		raise_outcome({OutcomeKind::SongReleasing, {}});
		raise_outcome({OutcomeKind::SongSwapped, {}});
		set_outcome_host(nullptr);
		expect(g_hosted).to_equal(std::vector{OutcomeKind::SongReleasing, OutcomeKind::SongSwapped});
		Outcome out{};
		while (outcomes().pop(out)) {}
	});

	it("answers working_up from either queue", _ {
		Outcome out{};
		while (outcomes().pop(out)) {}
		raise_outcome({OutcomeKind::LoadBegan, DocumentOutcome{Document::Song, 0}});
		expect(working_up()).to_be_true();
		raise_outcome({OutcomeKind::LoadEnded, DocumentOutcome{Document::Song, 0}});
		while (outcomes().pop(out)) {}
	});

	it("keeps an earlier outcome through a tick that begins more takes than the ring holds", _ {
		Outcome out{};
		while (outcomes().pop(out)) {}
		const uint32_t dropped_before = dropped_outcomes();
		raise_outcome({OutcomeKind::Failed, FailureOutcome{3, Where::Cartridge, 0}});
		// The host handles a take at the raise and no service reads it, so a launch of many armed clips leaves the ring alone.
		for (size_t i = 0; i < 4 * kOutcomeCapacity; i++) {
			raise_outcome({OutcomeKind::TakeBegan, ClipOutcome{uint32_t(i)}});
			raise_outcome({OutcomeKind::SessionTakeBegan, SessionTakeOutcome{uint32_t(i), false}});
		}
		expect(dropped_outcomes() - dropped_before).to_equal(uint32_t{0});
		expect(outcomes().size()).to_equal(size_t{1});
		expect(outcomes().pop(out)).to_equal(true);
		expect(out.kind).to_equal(OutcomeKind::Failed);
	});

	it("says whether a host is installed", _ {
		set_outcome_host(&host);
		const int with = outcome_host_installed() ? 1 : 0;
		set_outcome_host(nullptr);
		const int without = outcome_host_installed() ? 1 : 0;
		expect(with).to_equal(1);
		expect(without).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(outcome_queue_spec, outcome_queue)
