#include "base/error.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/lane_write_scope.h"
#include "project/recorder.h"
#include "project/song.h"
#include "project/unrecorded.h"

#include <cppspec.hpp>

import std;
import deluge.project.transaction;
import deluge.commands.steps;
import deluge.commands.run;
import deluge.commands.history;

using deluge::Error;
using deluge::commands::History;
using deluge::commands::kNoStep;
using deluge::commands::NoStep;
using deluge::commands::Run;
using deluge::commands::RunState;
using deluge::commands::StepId;
using deluge::commands::Steps;
using deluge::commands::VisitEnd;
using deluge::commands::VisitSteps;
using deluge::project::CapturedVersions;
using deluge::project::kUnrecorded;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::OutputRecords;
using deluge::project::Recorder;
using deluge::project::Transaction;

namespace {

constexpr uint32_t kOutput = 1;

/// A visit that counts what it is asked.
class FakeVisit final : public VisitSteps {
public:
	[[nodiscard]] bool is_open() const noexcept override { return open; }
	void record(deluge::project::Song& /*model*/, CapturedVersions pairs) override {
		recorded += pairs.of<OutputRecords>().size();
	}
	[[nodiscard]] std::expected<StepId, Error> commit() override {
		open = false;
		return StepId{9};
	}
	VisitEnd cancel() override {
		open = false;
		++cancels;
		return VisitEnd::PutBack;
	}
	bool open{true};
	std::size_t recorded{0};
	int cancels{0};
};

/// A step store that logs each call and answers what a leg sets.
class FakeSteps final : public Steps {
public:
	[[nodiscard]] RunState begin_run(bool records_behind) override { return {.records_behind = records_behind}; }
	void end_run(RunState& /*run*/) noexcept override { ++ends; }
	[[nodiscard]] std::optional<StepId> run_step(const RunState& run) const override {
		return run.step == kNoStep ? std::nullopt : std::optional{run.step};
	}
	[[nodiscard]] std::expected<StepId, Error> commit(deluge::project::Song& /*model*/, CapturedVersions pairs,
	                                                  RunState* run, NoStep no_step) override {
		++commits;
		last_pairs = pairs.of<OutputRecords>().size();
		last_no_step = no_step;
		last_run_step = run != nullptr ? std::optional{run->step} : std::nullopt;
		if (run != nullptr) {
			run->step = next_id;
		}
		return next_id;
	}
	[[nodiscard]] std::expected<StepId, Error> undo() override { return StepId{3}; }
	[[nodiscard]] std::expected<StepId, Error> redo() override { return StepId{4}; }
	[[nodiscard]] Error undo_refusal() const override { return Error::BUG; }
	[[nodiscard]] std::optional<StepId> next_undo() const override { return StepId{5}; }
	[[nodiscard]] std::optional<StepId> next_redo() const override { return StepId{6}; }
	[[nodiscard]] VisitSteps* open_visit() override { return &visit; }
	void free_visit(VisitSteps* /*visit*/) noexcept override { ++visits_freed; }
	void enforce_budget() override { ++budgets; }
	void clear() override { ++clears; }

	StepId next_id{7};
	int commits{0};
	int ends{0};
	int budgets{0};
	int clears{0};
	int visits_freed{0};
	std::size_t last_pairs{0};
	NoStep last_no_step{NoStep::Refuse};
	std::optional<StepId> last_run_step;
	FakeVisit visit;
};

/// @return A song holding the output kOutput named "a", written outside any transaction.
deluge::project::Song song_with_output() {
	deluge::project::Song song;
	const LaneWriteScope fresh{LaneWrite::Fresh};
	song.output_structure.write(kOutput, kUnrecorded)->identity.write().name = "a";
	return song;
}

/// @brief Names kOutput @p name in @p song, noted into @p tx.
void rename(deluge::project::Song& song, Transaction& tx, const std::string& name) {
	const LaneWriteScope edit{LaneWrite::Edit};
	song.output_structure.write(kOutput, Recorder{tx}.sink<OutputRecords>(song))->identity.write().name = name;
}

} // namespace

// clang-format off
describe history("the history's API over a step store", ${
	it("commits nothing of an empty transaction", _ {
		deluge::project::Song song = song_with_output();
		FakeSteps steps;
		History history{steps};
		Transaction tx{song};
		expect(std::pair{history.commit(std::move(tx)).value_or(99), steps.commits}).to_equal(std::pair{kNoStep, 0});
	});

	it("hands a transaction's pairs to the store", _ {
		deluge::project::Song song = song_with_output();
		FakeSteps steps;
		History history{steps};
		Transaction tx{song};
		rename(song, tx, "b");
		expect(history.commit(std::move(tx)).value_or(kNoStep)).to_equal(StepId{7});
		expect(std::tuple{steps.last_pairs, steps.last_no_step, steps.last_run_step})
		    .to_equal(std::tuple{1UZ, NoStep::FoldIntoNewest, std::optional<StepId>{}});
	});

	it("keeps the step the store gave a run", _ {
		deluge::project::Song song = song_with_output();
		FakeSteps steps;
		History history{steps};
		Run run = history.begin_run();
		Transaction first{song};
		rename(song, first, "b");
		(void)history.commit(std::move(first), &run);
		Transaction second{song};
		rename(song, second, "c");
		(void)history.commit(std::move(second), &run, NoStep::BreakHistory);
		expect(std::pair{steps.last_run_step, history.run_step(run)})
		    .to_equal(std::pair{std::optional{StepId{7}}, std::optional{StepId{7}}});
	});

	it("ends a run when its handle is dropped", _ {
		FakeSteps steps;
		History history{steps};
		{
			const Run run = history.begin_run();
		}
		expect(steps.ends).to_equal(1);
	});

	it("ends a run once", _ {
		FakeSteps steps;
		History history{steps};
		{
			Run run = history.begin_run();
			run.end();
		}
		expect(steps.ends).to_equal(1);
	});

	it("ends nothing of a moved-from run", _ {
		FakeSteps steps;
		History history{steps};
		{
			Run run = history.begin_run();
			const Run moved{std::move(run)};
		}
		expect(steps.ends).to_equal(1);
	});

	it("begins a records-behind run", _ {
		FakeSteps steps;
		History history{steps};
		const Run run = history.begin_run(true);
		expect(run.records_behind()).to_be_true();
	});

	it("begins a records-behind run for the owner it names", _ {
		FakeSteps steps;
		History history{steps};
		Run run = history.begin_run_behind(7);
		expect(run.records_behind()).to_be_true();
		expect(run.state_for(steps)->owner).to_equal(7U);
	});

	it("records a visit's pairs into its own step", _ {
		deluge::project::Song song = song_with_output();
		FakeSteps steps;
		History history{steps};
		deluge::commands::Visit visit = history.open_visit();
		Transaction tx{song};
		rename(song, tx, "b");
		visit.record(std::move(tx));
		expect(std::pair{steps.visit.recorded, visit.commit().value_or(kNoStep)}).to_equal(std::pair{1UZ, StepId{9}});
	});

	it("cancels an open visit when dropped", _ {
		FakeSteps steps;
		History history{steps};
		{
			const deluge::commands::Visit visit = history.open_visit();
		}
		expect(std::pair{steps.visit.cancels, steps.visits_freed}).to_equal(std::pair{1, 1});
	});

	it("passes undo, redo and the heads through", _ {
		FakeSteps steps;
		History history{steps};
		expect(std::tuple{history.undo().value_or(kNoStep), history.redo().value_or(kNoStep), history.next_undo(),
		                  history.next_redo(), history.undo_refusal()})
		    .to_equal(std::tuple{StepId{3}, StepId{4}, std::optional{StepId{5}}, std::optional{StepId{6}}, Error::BUG});
	});

	it("passes the budget and the clear through", _ {
		FakeSteps steps;
		History history{steps};
		history.enforce_budget();
		history.clear();
		expect(std::pair{steps.budgets, steps.clears}).to_equal(std::pair{1, 1});
	});
});
// clang-format on

CPPSPEC_SPEC(history)
