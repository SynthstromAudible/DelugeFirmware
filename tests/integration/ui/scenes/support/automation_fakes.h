#pragma once

/// @file
/// @brief Fakes of the automation scene's fact port and selection, for the scenes' specs: the facts answer from public
///        fields, the selection records each call as a line and the facts' `selected` reads it back.

#include "project/clip_address.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/automation_facts.h"

#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace deluge::ui::scenes::spec {

/// @brief A `bind::AutomationFacts` answering from its fields: a lane, a knob position and a label per address (none
///        for an address it does not hold), and one owner's overview, grid, walk and selection.
struct FakeAutomationFacts final : bind::AutomationFacts {
	std::vector<std::pair<project::ParamAddress, bind::LaneFacts>> lanes;
	std::vector<std::pair<project::ParamAddress, int32_t>> knobs;
	std::vector<std::pair<project::ParamAddress, std::string>> labels;
	bind::ShortcutMarks marks{};
	std::array<std::array<std::optional<project::ParamTarget>, bind::kShortcutRows>, bind::kLaneColumns> grid{};
	std::array<std::array<std::optional<uint8_t>, bind::kShortcutRows>, bind::kLaneColumns> ccs{};
	std::vector<project::ParamTarget> walk_order;
	bind::LaneOwner owner{};
	std::optional<project::ParamTarget> selection;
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
	[[nodiscard]] std::optional<project::ParamTarget> selected(const bind::LaneOwner& /*owner*/) const override {
		return selection;
	}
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
	[[nodiscard]] std::string cc_name(const bind::LaneOwner& /*owner*/, uint8_t cc) const override {
		return std::format("CC {}", cc);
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

	void select_param(const bind::LaneOwner& owner, project::ParamTarget target) override {
		calls.push_back(std::format("select {}:{} on {}:{}", std::to_underlying(target.space), target.id.value,
		                            std::to_underlying(owner.owner.kind), owner.owner.id));
		facts_.selection = target;
	}

private:
	FakeAutomationFacts& facts_;
};

} // namespace deluge::ui::scenes::spec
