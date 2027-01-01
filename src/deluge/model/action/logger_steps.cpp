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

#include "model/action/logger_steps.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/step_owner.h"
#include "model/clip/clip_reconciler.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/version_visit.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/lane_publication.h"
#include "playback/playhead_checks.h"
#include "playback/recording_pass.h"
#include "project/captured_versions.h"
#include "project/lane_write_scope.h"

import std.compat;
import deluge.base.contract;
import deluge.commands.steps;

using namespace deluge::site::literals;

namespace deluge::model {

namespace {

/// @return The pass a records-behind run records for.
playback::RecordingPass pass_of(const commands::RunState& run) {
	return playback::RecordingPass{run.owner};
}

/// @return Whether the UI's joinable veto lets a run's commit join @p step: none sent, or it names the step.
bool joinable(const Action& step) {
	const std::optional<ActionLogger::StepGates>& gates = actionLogger.step_gates();
	return !gates || gates->joinable == step.id;
}

/// @return The step @p run's next commit joins, or null where it opens one.
Action* joined_step(const commands::RunState& run) {
	if (run.records_behind) {
		return actionLogger.open_step_of(StepOwner{pass_of(run)});
	}
	Action* const newest = actionLogger.firstAction[BEFORE];
	if (run.step == commands::kNoStep || newest == nullptr || newest->id != run.step || !newest->openForAdditions
	    || !joinable(*newest)) {
		return nullptr;
	}
	return newest;
}

/// A visit's held step: a VersionVisit, opened on the current song.
class LoggerVisit final : public commands::VisitSteps {
public:
	LoggerVisit() : visit_{ActionType::MISC} {}
	[[nodiscard]] bool open(::Song& song) {
		song_ = &song;
		return visit_.open(song);
	}
	[[nodiscard]] bool is_open() const noexcept override { return visit_.is_open(); }
	void record(project::Song& model, project::CapturedVersions pairs) override {
		contract::check(song_ != nullptr && &song_->project == &model, "CmVm a visit's record of another model"_f);
		if (song_ == nullptr || &song_->project != &model) {
			return;
		}
		visit_.record(std::move(pairs));
	}
	[[nodiscard]] std::expected<commands::StepId, Error> commit() override { return visit_.commit(); }
	commands::VisitEnd cancel() override {
		switch (visit_.cancel()) {
		case edits::VisitCancel::PutBack:
			return commands::VisitEnd::PutBack;
		case edits::VisitCancel::Partly:
			return commands::VisitEnd::Partly;
		case edits::VisitCancel::Dropped:
			return commands::VisitEnd::Dropped;
		}
		return commands::VisitEnd::Dropped;
	}

private:
	edits::VersionVisit visit_;
	::Song* song_ = nullptr; ///< The song it was opened on.
};

/// @brief What an undo or redo did, the logger's revert count having been @p before it.
/// @param other The head of the list a reverted step goes to (the redo list's after an undo): the step reverted, an
///              empty newest step the revert dropped on the way not counted.
/// @return The step reverted; NO_ERROR_BUT_GET_OUT when none was; UNSPECIFIED when the revert failed part-way, which
///         wipes the history.
std::expected<commands::StepId, Error> reverted_onto(uint32_t before, std::optional<commands::StepId> other) {
	if (actionLogger.revertGeneration() == before) {
		return std::unexpected{Error::NO_ERROR_BUT_GET_OUT};
	}
	if (!other) {
		return std::unexpected{Error::UNSPECIFIED};
	}
	return *other;
}

} // namespace

commands::RunState LoggerSteps::begin_run(bool records_behind) {
	return commands::RunState{.records_behind = records_behind,
	                          .owner = records_behind ? std::to_underlying(playback::current_pass()) : 0};
}

void LoggerSteps::end_run(commands::RunState& run) noexcept {
	if (run.records_behind) {
		// A pass the drain closed already (close_passes_before) has nothing left to close: the budget drops its step
		// at the next opening, as after any drain
		if (actionLogger.open_step_of(StepOwner{pass_of(run)}) != nullptr) {
			actionLogger.close_pass(pass_of(run));
		}
		return;
	}
	if (run.step != commands::kNoStep) {
		actionLogger.close_step(run.step);
	}
}

std::optional<commands::StepId> LoggerSteps::run_step(const commands::RunState& run) const {
	const Action* const step = joined_step(run);
	return step != nullptr ? std::optional{commands::StepId{step->id}} : std::nullopt;
}

std::expected<commands::StepId, Error> LoggerSteps::commit(project::Song& model, project::CapturedVersions pairs,
                                                           commands::RunState* run, commands::NoStep no_step) {
	contract::check(!project::on_render_tier(), "CmRt a commit on the render tier"_f);
	contract::check(currentSong != nullptr && &currentSong->project == &model, "CmMd a commit of another model"_f);
	if (project::on_render_tier() || currentSong == nullptr || &currentSong->project != &model) {
		return std::unexpected{Error::BUG};
	}
	::Song& song = *currentSong;
	Action* step = nullptr;
	if (run != nullptr && run->records_behind) {
		step = actionLogger.step_for(ActionType::RECORD, StepOwner{pass_of(*run)});
	}
	else if (Action* const joined = run != nullptr ? joined_step(*run) : nullptr; joined != nullptr) {
		playback::noteActionBegun();
		actionLogger.deleteLog(AFTER); // a change recorded ends what there was to redo
		actionLogger.updateAction(joined);
		step = joined;
	}
	else {
		step = actionLogger.open_step_for_commit();
	}
	if (step != nullptr) {
		edits::record_pairs(*step, song, std::move(pairs));
		if (run != nullptr) {
			run->step = step->id;
		}
		edits::settle_kept_drums(song);
		return step->id;
	}
	switch (no_step) {
	case commands::NoStep::FoldIntoNewest: {
		edits::fold_into_newest(song, std::move(pairs));
		const Action* const newest = actionLogger.firstAction[BEFORE];
		return newest != nullptr ? newest->id : commands::kNoStep;
	}
	case commands::NoStep::BreakHistory:
		actionLogger.note_record_failed();              // done with no undo: older steps must not replay onto it
		song.live.drum_hibernation.let_go_unheld(song); // no step holds what it replaced
		song.live.parked.let_go_unheld_unparkable(song);
		song.live.unlisted_clips.let_go_unheld(song); // nor a clip it removed
		return commands::kNoStep;
	case commands::NoStep::Refuse: {
		// What the write changed goes back, as an undo of a step holding only it would put it back
		modulation::LaneOperation operation; // its lanes published for the render once it is whole
		{
			const project::LaneWriteScope scope{project::LaneWrite::Undo};
			// Asking for the step already ended the redo history and closed the newest step, as a gesture's ask does
			edits::RecordPairs back{std::move(pairs), &song};
			edits::Context ctx{song, song.project};
			if (!back.apply(ctx)) {
				actionLogger.note_record_failed(); // put back only in part: older steps must not replay onto it
			}
		}
		model::settle_waiting_clips(song); // a clip the put-back listed is back, or left unmade
		return std::unexpected{Error::INSUFFICIENT_RAM};
	}
	}
	return std::unexpected{Error::BUG};
}

std::expected<commands::StepId, Error> LoggerSteps::undo() {
	const uint32_t before = actionLogger.revertGeneration();
	actionLogger.undo();
	return reverted_onto(before, next_redo());
}

std::expected<commands::StepId, Error> LoggerSteps::redo() {
	const uint32_t before = actionLogger.revertGeneration();
	actionLogger.redo();
	return reverted_onto(before, next_undo());
}

Error LoggerSteps::undo_refusal() const {
	const Action* const head = actionLogger.firstAction[BEFORE];
	if (head == nullptr || currentSong == nullptr || actionLogger.preview_open()
	    || actionLogger.visit_refuses_reversion()) {
		return Error::NO_ERROR_BUT_GET_OUT;
	}
	return head->revert_refusal(*currentSong);
}

std::optional<commands::StepId> LoggerSteps::next_undo() const {
	const Action* const head = actionLogger.firstAction[BEFORE];
	return head != nullptr ? std::optional{commands::StepId{head->id}} : std::nullopt;
}

std::optional<commands::StepId> LoggerSteps::next_redo() const {
	const Action* const head = actionLogger.firstAction[AFTER];
	return head != nullptr ? std::optional{commands::StepId{head->id}} : std::nullopt;
}

commands::VisitSteps* LoggerSteps::open_visit() {
	if (currentSong == nullptr) {
		return nullptr;
	}
	void* const memory = memory::alloc_sdram(sizeof(LoggerVisit));
	if (memory == nullptr) {
		return nullptr;
	}
	auto* const visit = new (memory) LoggerVisit{};
	if (!visit->open(*currentSong)) {
		visit->~LoggerVisit();
		memory::dealloc(memory);
		return nullptr;
	}
	return visit;
}

void LoggerSteps::free_visit(commands::VisitSteps* visit) noexcept {
	if (visit != nullptr) {
		visit->~VisitSteps();
		memory::dealloc(visit);
	}
}

void LoggerSteps::enforce_budget() {
	actionLogger.enforce_budget();
}

void LoggerSteps::clear() {
	actionLogger.deleteAllLogs();
}

} // namespace deluge::model
