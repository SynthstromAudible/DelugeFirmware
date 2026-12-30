#include "project/lane_write_scope.h"

#include "project/node_state.h"
import std.compat;

namespace deluge::project {

namespace {

/// The check's state: each tier's scopes, and the hooks. The render preempts the interaction tier (or, on the host,
/// runs beside it) inside a scope of the interaction tier's, so each keeps its own innermost scope.
struct WritePath {
	LaneWriteScope* innermost{nullptr};        ///< the interaction tier's
	LaneWriteScope* render_innermost{nullptr}; ///< the render's
	uint32_t unscoped{0};
	uint32_t unscoped_records{0};
	uint32_t unheld_record_edits{0};
	void (*unheld_record_edit_hook)(){nullptr};
	void (*unrecorded_hook)(){nullptr};
	void (*unscoped_hook)(){nullptr};
	void (*unscoped_record_hook)(){nullptr};
	bool (*on_render_tier)(){nullptr};
};

WritePath& write_path() noexcept {
	static WritePath path;
	return path;
}

/// The calling tier's innermost scope.
LaneWriteScope*& innermost_here() noexcept {
	WritePath& path = write_path();
	return path.on_render_tier != nullptr && path.on_render_tier() ? path.render_innermost : path.innermost;
}

} // namespace

LaneWriteScope::LaneWriteScope(LaneWrite kind) noexcept : kind_{kind}, stack_{&innermost_here()}, outer_{*stack_} {
	*stack_ = this;
}

LaneWriteScope::~LaneWriteScope() {
	*stack_ = outer_;
}

DefaultWriteScope::DefaultWriteScope(LaneWrite kind) noexcept {
	if (innermost_here() == nullptr) {
		scope_.emplace(kind);
	}
}

std::optional<LaneWrite> current_lane_write() noexcept {
	const LaneWriteScope* const scope = innermost_here();
	return scope != nullptr ? std::optional<LaneWrite>{scope->kind_} : std::nullopt;
}

void note_lane_write() noexcept {
	WritePath& path = write_path();
	if (path.on_render_tier != nullptr && path.on_render_tier()) {
		return; // the render writes its own working copies, which the commit lands under its own scope
	}
	LaneWriteScope* const scope = path.innermost;
	if (scope == nullptr) {
		++path.unscoped;
		if (path.unscoped_hook != nullptr) {
			path.unscoped_hook();
		}
		return;
	}
	if (scope->kind_ == LaneWrite::Unrecorded && !scope->wrote_) {
		scope->wrote_ = true;
		if (path.unrecorded_hook != nullptr) {
			path.unrecorded_hook();
		}
	}
}

void note_record_write() noexcept {
	WritePath& path = write_path();
	if (path.innermost != nullptr || (path.on_render_tier != nullptr && path.on_render_tier())) {
		return;
	}
	++path.unscoped_records;
	if (path.unscoped_record_hook != nullptr) {
		path.unscoped_record_hook();
	}
}

void note_unheld_record_edit() noexcept {
	WritePath& path = write_path();
	if (path.on_render_tier != nullptr && path.on_render_tier()) {
		return;
	}
	const std::optional<LaneWrite> kind = current_lane_write();
	if (kind != LaneWrite::Edit && kind != LaneWrite::RecordingCommit) {
		return;
	}
	++path.unheld_record_edits;
	if (path.unheld_record_edit_hook != nullptr) {
		path.unheld_record_edit_hook();
	}
}

uint32_t unheld_record_edits() noexcept {
	return write_path().unheld_record_edits;
}

void reset_unheld_record_edits() noexcept {
	write_path().unheld_record_edits = 0;
}

void set_unheld_record_edit_hook(void (*hook)()) noexcept {
	write_path().unheld_record_edit_hook = hook;
}

uint32_t unscoped_record_writes() noexcept {
	return write_path().unscoped_records;
}

void reset_unscoped_record_writes() noexcept {
	write_path().unscoped_records = 0;
}

void set_unscoped_record_write_hook(void (*hook)()) noexcept {
	write_path().unscoped_record_hook = hook;
}

uint32_t unscoped_lane_writes() noexcept {
	return write_path().unscoped;
}

void reset_unscoped_lane_writes() noexcept {
	write_path().unscoped = 0;
}

void set_unrecorded_write_hook(void (*hook)()) noexcept {
	write_path().unrecorded_hook = hook;
}

void set_unscoped_write_hook(void (*hook)()) noexcept {
	write_path().unscoped_hook = hook;
}

void set_render_tier_query(bool (*on_render_tier)()) noexcept {
	write_path().on_render_tier = on_render_tier;
}

bool on_render_tier() noexcept {
	const WritePath& path = write_path();
	return path.on_render_tier != nullptr && path.on_render_tier();
}

} // namespace deluge::project
