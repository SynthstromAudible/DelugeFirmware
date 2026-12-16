#pragma once
/// @file
/// @brief What each owner record will hold once an undo step's newer records have gone back, for the step's
/// pre-check (RecordPairs::refusal): the record-pair counterpart of LaneStates.

#include "project/baselines.h"
#include "project/doc_output.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace deluge::edits {

/// @brief The version each record will hold once the step's records judged so far have gone back, keyed by its store
///        and key. A step's pre-check walks its records in revert order, each reading its records here (the live
///        record where none has written) and writing what its own revert leaves. A record of the step that restores
///        no owner record (an unconverted inverse) writes nothing here, though its revert may write one: the pre-check
///        then judges that record by what it held before. Each pair's apply judges the live record again, and a clash
///        there refuses that record (Error::BUG) with nothing of it changed.
class RecordStates {
public:
	/// @return What an earlier-judged record leaves @p key's output record holding (an empty version: none), or null
	///         where none has touched it.
	[[nodiscard]] const project::Shared<project::DocOutput>* find(uint32_t key) const { return find_in(outputs_, key); }
	[[nodiscard]] const project::Shared<project::DocBaselines>* find(const project::OwnerId& key) const {
		return find_in(baselines_, key);
	}
	[[nodiscard]] const project::Shared<project::Track>* find(project::TrackId key) const {
		return find_in(tracks_, key);
	}

	/// @brief Says that, once the records judged so far have gone back, @p key's record holds @p version.
	void set(uint32_t key, project::Shared<project::DocOutput> version) { set_in(outputs_, key, std::move(version)); }
	void set(const project::OwnerId& key, project::Shared<project::DocBaselines> version) {
		set_in(baselines_, key, std::move(version));
	}
	void set(project::TrackId key, project::Shared<project::Track> version) {
		set_in(tracks_, key, std::move(version));
	}

private:
	template <class Key, class T>
	using Held = std::vector<std::pair<Key, project::Shared<T>>>;

	template <class Key, class T>
	[[nodiscard]] static const project::Shared<T>* find_in(const Held<Key, T>& held, const Key& key) {
		for (const auto& [at, version] : held) {
			if (at == key) {
				return &version;
			}
		}
		return nullptr;
	}
	template <class Key, class T>
	static void set_in(Held<Key, T>& held, const Key& key, project::Shared<T> version) {
		for (auto& [at, was] : held) {
			if (at == key) {
				was = std::move(version);
				return;
			}
		}
		held.emplace_back(key, std::move(version));
	}

	Held<uint32_t, project::DocOutput> outputs_;
	Held<project::OwnerId, project::DocBaselines> baselines_;
	Held<project::TrackId, project::Track> tracks_;
};

} // namespace deluge::edits
