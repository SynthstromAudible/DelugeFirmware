#pragma once

#include "project/node_state.h"
#include "project/param_address.h"

#include <optional>
#include <utility>
#include <vector>

namespace deluge::edits {

/// @brief The node-state id each lane will hold once an undo step's newer records have gone back, so each older record
///        is judged against the lane as it will find it rather than as the step left it. A step's pre-check walks its
///        records in revert order, each reading its lanes here and writing what its own revert leaves.
class LaneStates {
public:
	/// @brief What a lane will hold: an id, or none known (a revert that leaves a fresh id no record can name).
	struct Held {
		std::optional<project::NodeStateId> id;
	};

	/// @return What an earlier-judged record leaves @p address holding; null where none has touched it, so the lane
	///         holds what it holds now.
	[[nodiscard]] const Held* find(const project::ParamAddress& address) const noexcept {
		for (const auto& [at, held] : held_) {
			if (at == address) {
				return &held;
			}
		}
		return nullptr;
	}

	/// @brief Says that, once the records judged so far have gone back, @p address holds @p id (none: an id no record
	///        can name).
	void set(const project::ParamAddress& address, std::optional<project::NodeStateId> id) {
		for (auto& [at, held] : held_) {
			if (at == address) {
				held.id = id;
				return;
			}
		}
		held_.emplace_back(address, Held{id});
	}

private:
	std::vector<std::pair<project::ParamAddress, Held>> held_;
};

} // namespace deluge::edits
