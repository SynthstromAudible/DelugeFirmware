#pragma once

/// @file
/// @brief Fakes of the automation scene's fact port, selection and lane edits, for the scenes' specs: the facts answer
///        from public fields, the selection records each call as a line and the facts' `selected` reads it back, and
///        the edits record each call as a line and answer their refusals from public fields.

#include "project/clip_address.h"
#include "project/interpolation.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/automation_edits.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/velocity_edits.h"

#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deluge::ui::scenes::spec {

/// @brief A `bind::AutomationFacts` answering from its fields: a lane, a knob position and a label per address (none
///        for an address it does not hold), CC labels, and one owner's overview, grid, walk and selection.
struct FakeAutomationFacts final : bind::AutomationFacts {
	std::vector<std::pair<project::ParamAddress, bind::LaneFacts>> lanes;
	std::vector<std::pair<project::ParamAddress, int32_t>> knobs;
	std::vector<std::pair<project::ParamAddress, std::string>> labels;
	/// The MIDI owner's CC labels; `cc_name` falls back to the number, as the host's does.
	std::vector<std::pair<uint8_t, std::string>> cc_labels;
	bind::ShortcutMarks marks{};
	std::array<std::array<std::optional<project::ParamTarget>, bind::kShortcutRows>, bind::kLaneColumns> grid{};
	std::array<std::array<std::optional<uint8_t>, bind::kShortcutRows>, bind::kLaneColumns> ccs{};
	std::vector<project::ParamTarget> walk_order;
	bind::LaneOwner owner{};
	std::optional<project::ParamTarget> selection;
	bool affect_entire_lit = false;
	bind::TimelineLimits limits{};
	/// The window the last `lane` read was over.
	mutable std::optional<bind::LaneWindow> last_window;

	[[nodiscard]] std::optional<bind::LaneFacts> lane(const project::ParamAddress& address,
	                                                  bind::LaneWindow window) const override {
		last_window = window;
		return find(lanes, address);
	}
	[[nodiscard]] std::optional<int32_t> knob_at(const project::ParamAddress& address, int32_t /*pos*/) const override {
		return find(knobs, address);
	}
	[[nodiscard]] bool affect_entire(std::optional<project::ClipAddress> /*clip*/) const override {
		return affect_entire_lit;
	}
	[[nodiscard]] std::optional<int32_t> shown_knob(const project::ParamAddress& address) const override {
		return find(knobs, address);
	}
	[[nodiscard]] bind::TimelineLimits timeline_limits(std::optional<project::ClipAddress> /*clip*/) const override {
		return limits;
	}
	[[nodiscard]] bind::ShortcutMarks overview(const bind::LaneOwner& /*owner*/) const override { return marks; }
	[[nodiscard]] std::optional<uint8_t> midi_cc_at(uint8_t x, uint8_t y) const override { return ccs[x][y]; }
	[[nodiscard]] std::optional<project::ParamTarget> param_at(const bind::LaneOwner& /*owner*/, uint8_t x,
	                                                           uint8_t y) const override {
		return grid[x][y];
	}
	[[nodiscard]] std::optional<bind::ShortcutPad> shortcut_of(const bind::LaneOwner& /*owner*/,
	                                                           project::ParamTarget target) const override {
		for (uint8_t x = 0; x < bind::kLaneColumns; ++x) {
			for (uint8_t y = 0; y < bind::kShortcutRows; ++y) {
				if (grid[x][y] == target) {
					return bind::ShortcutPad{.x = x, .y = y};
				}
			}
		}
		return std::nullopt;
	}
	[[nodiscard]] std::vector<project::ParamTarget> walk(const bind::LaneOwner& /*owner*/) const override {
		return walk_order;
	}
	[[nodiscard]] bind::LaneOwner owner_of(std::optional<project::ClipAddress> /*clip*/,
	                                       bool /*arrangement*/) const override {
		return owner;
	}
	[[nodiscard]] std::optional<bind::ShortcutPad> selected_shortcut(const bind::LaneOwner& owner) const override {
		return selection ? shortcut_of(owner, *selection) : std::nullopt;
	}
	[[nodiscard]] std::optional<project::ParamTarget> selected(const bind::LaneOwner& /*owner*/) const override {
		return selection;
	}
	[[nodiscard]] bool param_editor_selected() const override { return selection.has_value(); }
	[[nodiscard]] bind::ParamLabel label(const project::ParamAddress& address) const override {
		return {.name = find(labels, address).value_or(std::string{})};
	}
	[[nodiscard]] bind::ValueText value_text(const project::ParamAddress& /*address*/, int32_t knob,
	                                         std::optional<int32_t> right_knob) const override {
		if (right_knob) {
			return {.left = std::format("L: {}", knob), .right = std::format("R: {}", *right_knob)};
		}
		return {.left = std::format("{}", knob)};
	}
	[[nodiscard]] std::string cc_name(const bind::LaneOwner& owner, uint8_t cc) const override {
		const std::string label = cc_label(owner, cc);
		return label.empty() ? std::format("CC {}", cc) : label;
	}
	[[nodiscard]] std::string cc_label(const bind::LaneOwner& /*owner*/, uint8_t cc) const override {
		for (const auto& [at, label] : cc_labels) {
			if (at == cc) {
				return label;
			}
		}
		return {};
	}

private:
	template <typename T>
	[[nodiscard]] static std::optional<T> find(const std::vector<std::pair<project::ParamAddress, T>>& rows,
	                                           const project::ParamAddress& address) {
		for (const auto& [at, value] : rows) {
			if (at == address) {
				return value;
			}
		}
		return std::nullopt;
	}
};

/// @brief A recording `bind::AutomationSelection`: each call a line in `calls`, its target the facts' selection.
struct RecordingAutomationSelection final : bind::AutomationSelection {
	explicit RecordingAutomationSelection(FakeAutomationFacts& facts) : facts_(facts) {}
	std::vector<std::string> calls;
	/// The pad the last selection named.
	std::optional<bind::ShortcutPad> shortcut;

	void select_param(const bind::LaneOwner& owner, project::ParamTarget target,
	                  std::optional<bind::ShortcutPad> pad) override {
		shortcut = pad;
		calls.push_back(std::format("select {}:{} on {}:{}", std::to_underlying(target.space), target.id.value,
		                            std::to_underlying(owner.owner.kind), owner.owner.id));
		facts_.selection = target;
	}

	void clear_param(const bind::LaneOwner& owner) override {
		calls.push_back(std::format("clear on {}:{}", std::to_underlying(owner.owner.kind), owner.owner.id));
		facts_.selection.reset();
	}

	void select_note_velocity(const bind::LaneOwner& owner, bind::ShortcutPad pad) override {
		shortcut = pad;
		calls.push_back(std::format("velocity ({},{}) on {}:{}", pad.x, pad.y, std::to_underlying(owner.owner.kind),
		                            owner.owner.id));
		facts_.selection.reset();
	}

	void point_knobs(const project::ParamAddress& address, int32_t pos) override {
		calls.push_back(std::format("point {}:{} at {}", std::to_underlying(address.space), address.id.value, pos));
	}

private:
	FakeAutomationFacts& facts_;
};

/// @brief A recording `bind::AutomationEdits`: each call a line in `calls`; copy, paste and rename answer `copies`,
///        `pastes` and `renames`.
struct RecordingAutomationEdits final : bind::AutomationEdits {
	std::vector<std::string> calls;
	bool copies = true;
	bool pastes = true;
	bool renames = true;

	void write_region(const project::ParamAddress& address, bind::LaneRegion region, int32_t knob,
	                  project::Interpolation interpolation) override {
		calls.push_back(std::format("write {} {}+{} knob={} {}", text(address), region.pos, region.length, knob,
		                            text(interpolation)));
	}
	void fill_linear(const project::ParamAddress& address, bind::LanePoint from, bind::LanePoint to,
	                 bind::LaneWindow window, project::Interpolation interpolation) override {
		calls.push_back(std::format("fill {} {}@{} -> {}@{} {}/{} {}", text(address), from.knob, from.pos, to.knob,
		                            to.pos, window.x_scroll, window.x_zoom, text(interpolation)));
	}
	void write_at_knobs(const project::ParamAddress& address, int32_t knob) override {
		calls.push_back(std::format("write_at_knobs {} knob={}", text(address), knob));
	}
	void make_lane(const project::ParamAddress& address) override { calls.push_back("make_lane " + text(address)); }
	// The UI's mode is the host's, no edit: not recorded.
	void begin_hold() override {}
	void end_hold() override { calls.emplace_back("end_hold"); }
	void shift(const project::ParamAddress& address, int32_t ticks) override {
		calls.push_back(std::format("shift {} {}", text(address), ticks));
	}
	bool clear(const project::ParamAddress& address) override {
		calls.push_back("clear " + text(address));
		return false;
	}
	bool clear_all(const bind::LaneOwner& owner) override {
		calls.push_back(std::format("clear_all {}:{}", std::to_underlying(owner.owner.kind), owner.owner.id));
		return false;
	}
	bind::CopyResult copy(const project::ParamAddress& address, bind::LaneWindow window) override {
		calls.push_back(std::format("copy {} {}/{}", text(address), window.x_scroll, window.x_zoom));
		return copies ? bind::CopyResult::Copied : bind::CopyResult::Skipped;
	}
	bind::PasteResult paste(const project::ParamAddress& address, bind::LaneWindow window) override {
		calls.push_back(std::format("paste {} {}/{}", text(address), window.x_scroll, window.x_zoom));
		return pastes ? bind::PasteResult::Pasted : bind::PasteResult::Skipped;
	}
	bool rename_cc(const bind::LaneOwner& owner, uint8_t cc, std::string_view name) override {
		calls.push_back(
		    std::format("rename {}:{} cc{} {}", std::to_underlying(owner.owner.kind), owner.owner.id, cc, name));
		return renames;
	}

private:
	[[nodiscard]] static std::string text(const project::ParamAddress& address) {
		return std::format("{}:{}/{}:{}", std::to_underlying(address.owner.kind), address.owner.id,
		                   std::to_underlying(address.space), address.id.value);
	}
	[[nodiscard]] static std::string text(project::Interpolation interpolation) {
		return std::format("in={} out={}", interpolation.ramp_in ? 1 : 0, interpolation.ramp_out ? 1 : 0);
	}
};

/// @brief A recording `bind::VelocityEdits`: each call a line in `calls`; `set` answers whether `sets`, `scale` and
///        `nudge_step` answer `answer`, `clear_row` answers `cleared`.
struct RecordingVelocityEdits final : bind::VelocityEdits {
	std::vector<std::string> calls;
	bool sets = true;
	std::optional<uint8_t> answer = 64;
	bool cleared = true;

	std::optional<bind::SeenVelocity> set(project::NoteSpan note, uint8_t velocity) override {
		calls.push_back(std::format("set {} to {}", text(note), velocity));
		return sets ? std::optional{bind::SeenVelocity{velocity}} : std::nullopt;
	}
	std::optional<bind::ScaledVelocity> scale(project::NoteSpan square, uint8_t highest) override {
		calls.push_back(std::format("scale {} to {}", text(square), highest));
		return answer.transform(
		    [](uint8_t mean) { return bind::ScaledVelocity{.mean = mean, .seen = bind::SeenVelocity{mean}}; });
	}
	void scale_step(bind::FoldStep step, uint8_t highest) override {
		calls.push_back(std::format("scale_step {} to {}", text(step), highest));
	}
	void ramp(std::span<const bind::ScaledSquare> squares) override {
		std::string line = "ramp";
		for (const bind::ScaledSquare& s : squares) {
			line += std::format(" {}={}", text(s.square), s.highest);
		}
		calls.push_back(line);
	}
	void ramp_steps(std::span<const bind::ScaledStep> steps) override {
		std::string line = "ramp_steps";
		for (const bind::ScaledStep& s : steps) {
			line += std::format(" {}={}", text(s.step), s.highest);
		}
		calls.push_back(line);
	}
	std::optional<uint8_t> nudge_step(bind::FoldStep step, int32_t offset) override {
		calls.push_back(std::format("nudge_step {} by {}", text(step), offset));
		return answer;
	}
	bool clear_row(project::NoteRowAddress row) override {
		calls.push_back(std::format("clear_row {}:{}", std::to_underlying(row.clip), std::to_underlying(row.row)));
		return cleared;
	}
	void end_step() override { calls.push_back("end_step"); }

private:
	[[nodiscard]] static std::string text(const project::NoteSpan& span) {
		return std::format("{}:{}@{}+{}", std::to_underlying(span.row.clip), std::to_underlying(span.row.row), span.pos,
		                   span.length);
	}
	[[nodiscard]] static std::string text(const bind::FoldStep& step) {
		return std::format("{}[{},{})", step.clip.clip_id, step.pos, step.end);
	}
};

} // namespace deluge::ui::scenes::spec
