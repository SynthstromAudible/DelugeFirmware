#include "model/edits/recording.h"

#include "project/lane_write_scope.h"
#include "project/recorder.h"
#include "project/unrecorded.h"

import std.compat;
import deluge.base.contract;
import deluge.project.transaction;

using namespace deluge::site::literals;

namespace deluge::edits {

namespace recording_detail {

Slot& slot() noexcept {
	static Slot held;
	return held;
}

void check_model(const Slot& held, const project::Song& model) {
	deluge::contract::check(held.model == nullptr || held.model == &model, "RcMd"_f);
}

SlotScope::SlotScope() noexcept : slot_{project::on_render_tier() ? nullptr : &recording_detail::slot()} {
	if (slot_ != nullptr) {
		outer_ = *slot_;
		++slot_->depth;
	}
}

SlotScope::~SlotScope() {
	if (slot_ != nullptr) {
		// The slot goes back to what it held when this scope opened: only right while every scope opened since is
		// closed
		deluge::contract::check(slot_->depth == outer_.depth + 1, "RcSc"_f);
		*slot_ = outer_;
	}
}

} // namespace recording_detail

namespace {

/// @return Whether the write under way is one a step records.
[[nodiscard]] bool recorded_write() noexcept {
	const std::optional<project::LaneWrite> kind = project::current_lane_write();
	return kind == project::LaneWrite::Edit || kind == project::LaneWrite::RecordingCommit;
}

} // namespace

RecordInto::RecordInto(project::Transaction& transaction) : RecordInto{transaction, Nested{}} {
	// a nested apply passes its outer transaction on; a transaction of its own opens nested()
	deluge::contract::check(outer().transaction == nullptr || outer().transaction == &transaction, "RcIn"_f);
}

RecordInto::RecordInto(project::Transaction& transaction, Nested /*nested*/) {
	if (recording_detail::Slot* held = slot()) {
		*held = {.transaction = &transaction,
		         .model = &transaction.model(),
		         .quiet = {},
		         .frames = held->frames + 1,
		         .depth = held->depth};
	}
}

RecordNothing::RecordNothing(const project::Song& model) {
	if (recording_detail::Slot* held = slot()) {
		recording_detail::check_model(*held, model);
		held->model = &model;
		held->quiet = project::StoreSet::all();
		++held->frames;
	}
}

project::Recorder recorder() noexcept {
	if (project::on_render_tier()) {
		return project::kUnrecorded;
	}
	const recording_detail::Slot& held = recording_detail::slot();
	if (held.model == nullptr) {
		return project::kUnrecorded; // no step's transaction or shield open: a load's write, or an edit no step holds
	}
	if (held.transaction == nullptr) {
		return project::Recorder::shielding(*held.model, held.quiet);
	}
	if (!recorded_write()) {
		return project::Recorder::shielding(*held.model, project::StoreSet::all());
	}
	return project::Recorder{*held.transaction}.quieting(held.quiet);
}

project::Transaction* recording_past_shields() noexcept {
	if (project::on_render_tier() || !recorded_write()) {
		return nullptr;
	}
	return recording_detail::slot().transaction;
}

project::Transaction* recording_any() noexcept {
	project::Transaction* const transaction = recording_past_shields();
	return transaction != nullptr && recording_detail::slot().quiet != project::StoreSet::all() ? transaction : nullptr;
}

bool recording_open() noexcept {
	return !project::on_render_tier() && recording_detail::slot().frames > 0;
}

} // namespace deluge::edits
