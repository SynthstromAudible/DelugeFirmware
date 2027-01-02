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

module;

#include "base/error.h"
#include "project/captured_versions.h"

module deluge.commands.history;

import std;
import deluge.project.transaction;

namespace deluge::commands {

Visit::Visit(Visit&& other) noexcept : steps_{other.steps_}, visit_{std::exchange(other.visit_, nullptr)} {
}

Visit& Visit::operator=(Visit&& other) noexcept {
	if (this != &other) {
		if (is_open()) {
			(void)cancel();
		}
		release();
		steps_ = other.steps_;
		visit_ = std::exchange(other.visit_, nullptr);
	}
	return *this;
}

Visit::~Visit() {
	if (is_open()) {
		(void)cancel();
	}
	release();
}

bool Visit::is_open() const noexcept {
	return visit_ != nullptr && visit_->is_open();
}

// NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): take() consumes it; it cannot move
void Visit::record(project::Transaction&& transaction) {
	if (!is_open()) {
		return;
	}
	project::CapturedVersions pairs = transaction.take();
	if (!pairs.empty()) {
		visit_->record(transaction.model(), std::move(pairs));
	}
}

std::expected<StepId, Error> Visit::commit() {
	if (!is_open()) {
		release();
		return kNoStep;
	}
	std::expected<StepId, Error> step = visit_->commit();
	release();
	return step;
}

VisitEnd Visit::cancel() {
	if (!is_open()) {
		release();
		return VisitEnd::Dropped;
	}
	const VisitEnd end = visit_->cancel();
	release();
	return end;
}

void Visit::release() noexcept {
	if (VisitSteps* const visit = std::exchange(visit_, nullptr); visit != nullptr) {
		steps_->free_visit(visit);
	}
}

Run History::begin_run(bool records_behind) {
	return Run{steps_, steps_.begin_run(records_behind)};
}

Run History::begin_run_behind(std::uint32_t owner) {
	RunState state = steps_.begin_run(true);
	state.owner = owner;
	return Run{steps_, state};
}

std::optional<StepId> History::run_step(const Run& run) const {
	const RunState* const state = run.state_for(steps_);
	return state != nullptr ? steps_.run_step(*state) : std::nullopt;
}

// NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): take() consumes it; it cannot move
std::expected<StepId, Error> History::commit(project::Transaction&& transaction, Run* run, NoStep no_step) {
	project::CapturedVersions pairs = transaction.take();
	if (pairs.empty()) {
		return kNoStep;
	}
	RunState* const state = run != nullptr ? run->state_for(steps_) : nullptr;
	return steps_.commit(transaction.model(), std::move(pairs), state, no_step);
}

std::expected<StepId, Error> History::undo() {
	return steps_.undo();
}

std::expected<StepId, Error> History::redo() {
	return steps_.redo();
}

Error History::undo_refusal() const {
	return steps_.undo_refusal();
}

std::optional<StepId> History::next_undo() const {
	return steps_.next_undo();
}

std::optional<StepId> History::next_redo() const {
	return steps_.next_redo();
}

Visit History::open_visit() {
	return Visit{steps_, steps_.open_visit()};
}

void History::enforce_budget() {
	steps_.enforce_budget();
}

void History::clear() {
	steps_.clear();
}

} // namespace deluge::commands
