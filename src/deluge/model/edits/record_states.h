#pragma once
/// @file
/// @brief What each owner record will hold once an undo step's newer records have gone back, for the step's
/// pre-check (RecordPairs::refusal): the record-pair counterpart of LaneStates.

#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/shared.h"

import std.compat;

namespace deluge::edits {

/// @brief The version each record will hold once the step's records judged so far have gone back, keyed by its store
///        and key. A step's pre-check walks its records in revert order, each reading its records here (the live
///        record where none has written) and writing what its own revert leaves. A record of the step that restores
///        no owner record (an unconverted inverse) writes nothing here, though its revert may write one: the pre-check
///        then judges that record by what it held before. Each pair's apply judges the live record again, and a clash
///        there refuses that record (Error::BUG) with nothing of it changed.
class RecordStates {
public:
	/// @return What an earlier-judged record leaves store @p S's @p key holding (an empty version: none), or null where
	///         none has touched it.
	template <class S>
	[[nodiscard]] const project::Shared<typename S::Record>* find(const typename S::Key& key) const {
		for (const auto& [at, version] : held<S>()) {
			if (at == key) {
				return &version;
			}
		}
		return nullptr;
	}

	/// @brief Says that, once the records judged so far have gone back, store @p S's @p key holds @p version.
	template <class S>
	void set(const typename S::Key& key, project::Shared<typename S::Record> version) {
		auto& list = held<S>();
		for (auto& [at, was] : list) {
			if (at == key) {
				was = std::move(version);
				return;
			}
		}
		list.emplace_back(key, std::move(version));
	}

private:
	template <class S>
	using Held = std::vector<std::pair<typename S::Key, project::Shared<typename S::Record>>>;
	template <class List>
	struct Lists;
	template <class... S>
	struct Lists<project::StoreList<S...>> {
		using type = std::tuple<Held<S>...>;
	};

	template <class S>
	[[nodiscard]] Held<S>& held() {
		return std::get<project::capture_detail::IndexOf<S, project::CapturedStores>::value>(held_);
	}
	template <class S>
	[[nodiscard]] const Held<S>& held() const {
		return std::get<project::capture_detail::IndexOf<S, project::CapturedStores>::value>(held_);
	}

	Lists<project::CapturedStores>::type held_;
};

} // namespace deluge::edits
