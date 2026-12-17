#include "project/lane_write_scope.h"

#include "project/node_state.h"
#include <cstdint>
#include <optional>

namespace deluge::project {

namespace {

/// The check's state: the interaction tier's scopes (one context), and its hooks.
struct WritePath {
	LaneWriteScope* innermost{nullptr};
	uint32_t unscoped{0};
	uint32_t unscoped_records{0};
	void (*unrecorded_hook)(){nullptr};
	void (*unscoped_hook)(){nullptr};
	void (*unscoped_record_hook)(){nullptr};
	bool (*on_render_tier)(){nullptr};
};

WritePath& write_path() noexcept {
	static WritePath path;
	return path;
}

} // namespace

LaneWriteScope::LaneWriteScope(LaneWrite kind) noexcept : kind_{kind}, outer_{write_path().innermost} {
	write_path().innermost = this;
}

LaneWriteScope::~LaneWriteScope() {
	write_path().innermost = outer_;
}

DefaultWriteScope::DefaultWriteScope(LaneWrite kind) noexcept {
	if (write_path().innermost == nullptr) {
		scope_.emplace(kind);
	}
}

std::optional<LaneWrite> current_lane_write() noexcept {
	const LaneWriteScope* const scope = write_path().innermost;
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

} // namespace deluge::project
