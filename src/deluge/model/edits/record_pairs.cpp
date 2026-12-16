#include "model/edits/record_pairs.h"

#include "model/edits/record_projection.h"
#include "model/edits/record_states.h"
#include "model/instrument/kit_reconciler.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/parts.h"
#include "project/song.h"
#include "util/exceptions.h"

#include <algorithm>
#include <utility>

namespace deluge::edits {

namespace {

/// @return What a record holding @p live goes back to by @p before and @p after: @p before where it holds @p after
///         (or already holds @p before), by value, else @p live with the parts the step changed taken back; none for a
///         clash.
template <class T>
[[nodiscard]] std::optional<project::Shared<T>>
outcome(const project::Shared<T>& before, const project::Shared<T>& after, const project::Shared<T>& live) {
	// A record written since to the value it held is at that version still (a write that copied and changed nothing)
	const auto holds = [&](const project::Shared<T>& version) {
		return live == version || (live && version && *live == *version);
	};
	if (holds(after) || holds(before)) {
		return before;
	}
	if (!before || !after || !live) {
		return std::nullopt; // made or erased by the step, and changed since
	}
	std::expected<T, project::RestoreClash> restored = project::restore3(*before, *after, *live);
	if (!restored) {
		return std::nullopt;
	}
	return project::Shared<T>::make(std::move(*restored));
}

/// @return The record @p key's live version in @p ctx's model.
[[nodiscard]] project::Shared<project::DocOutput> live(const Context& ctx, uint32_t key) {
	return ctx.model.output_structure.version(key);
}
[[nodiscard]] project::Shared<project::DocBaselines> live(const Context& ctx, const project::OwnerId& key) {
	return ctx.model.baselines.by_owner.version(key);
}
[[nodiscard]] project::Shared<project::Track> live(const Context& ctx, project::TrackId key) {
	return ctx.model.topology.track_version(key);
}

/// @brief @p key's record in @p ctx's model holds @p version (none: erased).
void restore(Context& ctx, uint32_t key, project::Shared<project::DocOutput> version) {
	ctx.model.output_structure.restore(key, std::move(version));
}
void restore(Context& ctx, const project::OwnerId& key, project::Shared<project::DocBaselines> version) {
	ctx.model.baselines.by_owner.restore(key, std::move(version));
}
void restore(Context& ctx, project::TrackId key, project::Shared<project::Track> version) {
	ctx.model.topology.restore_track(key, std::move(version));
}

/// @brief Each pair of @p pairs, its outcome in @p ctx: the version the record goes back to, and the one it holds
///        now. False for a clash.
template <class Key, class T>
[[nodiscard]] bool outcomes(const Context& ctx, const project::model_vector<project::VersionPair<Key, T>>& pairs,
                            project::model_vector<project::VersionPair<Key, T>>& out) {
	out.reserve(pairs.size());
	for (const auto& pair : pairs) {
		project::Shared<T> now = live(ctx, pair.key);
		std::optional<project::Shared<T>> back = outcome(pair.before, pair.after, now);
		if (!back) {
			return false;
		}
		out.push_back({.key = pair.key, .before = std::move(now), .after = std::move(*back)});
	}
	return true;
}

/// @brief Judges each pair of @p pairs against what @p states says its record will hold (the live record where it
///        says nothing), writing what this revert leaves back into @p states. False for a clash.
template <class Key, class T>
[[nodiscard]] bool judge(const Context& ctx, const project::model_vector<project::VersionPair<Key, T>>& pairs,
                         RecordStates& states) {
	for (const auto& pair : pairs) {
		const project::Shared<T>* held = states.find(pair.key);
		const std::optional<project::Shared<T>> back =
		    outcome(pair.before, pair.after, held != nullptr ? *held : live(ctx, pair.key));
		if (!back) {
			return false;
		}
		states.set(pair.key, *back);
	}
	return true;
}

/// @return The bytes @p pair holds that its two versions do not share.
template <class Key, class T>
[[nodiscard]] std::size_t pair_bytes(const project::VersionPair<Key, T>& pair) {
	if (pair.before && pair.after) {
		return project::changed_bytes(*pair.before, *pair.after);
	}
	return pair.before || pair.after ? sizeof(T) : 0;
}

/// @brief Takes @p newer into @p into: a record in both keeps @p into's before and takes @p newer's after.
template <class Key, class T>
void fold_into(project::model_vector<project::VersionPair<Key, T>>& into,
               project::model_vector<project::VersionPair<Key, T>>& newer) {
	for (auto& pair : newer) {
		const auto held = std::ranges::find(into, pair.key, &project::VersionPair<Key, T>::key);
		if (held == into.end()) {
			into.push_back(std::move(pair));
		}
		else {
			held->after = std::move(pair.after);
		}
	}
	std::erase_if(into, [](const auto& pair) { return pair.before == pair.after; });
}

} // namespace

RecordPairs::RecordPairs(project::CapturedVersions pairs, ::Song* song) : pairs_{std::move(pairs)} {
	if (song != nullptr) {
		hold_rows(*song);
	}
}

RecordPairs::~RecordPairs() {
	for (const project::KitRowId id : held_) {
		song_->live.drum_hibernation.release(*song_, id);
	}
}

void RecordPairs::hold_rows(::Song& song) {
	project::model_vector<project::KitRowId> named;
	for (const auto& pair : pairs_.tracks) {
		for (const project::Shared<project::Track>* version : {&pair.before, &pair.after}) {
			if (!*version || !(*version)->device.kit) {
				continue;
			}
			for (const project::KitRow& row : (*version)->device.kit->rows) {
				if (!std::ranges::contains(named, row.id)) {
					named.push_back(row.id);
				}
			}
		}
	}
	for (const project::KitRowId id : named) {
		song.live.drum_hibernation.hold(id);
	}
	for (const project::KitRowId id : held_) {
		song_->live.drum_hibernation.release(*song_, id);
	}
	held_ = std::move(named);
	song_ = &song;
}

std::expected<Inverse, Error> RecordPairs::apply(Context& ctx) {
	project::CapturedVersions next;
	try {
		if (!outcomes(ctx, pairs_.outputs, next.outputs) || !outcomes(ctx, pairs_.baselines, next.baselines)
		    || !outcomes(ctx, pairs_.tracks, next.tracks)) {
			return std::unexpected(Error::BUG); // the step's pre-check refuses a clash first
		}
	} catch (deluge::exception&) {
		return std::unexpected(Error::INSUFFICIENT_RAM); // nothing changed
	}
	for (const auto& pair : next.outputs) {
		restore(ctx, pair.key, pair.after);
	}
	for (const auto& pair : next.baselines) {
		restore(ctx, pair.key, pair.after);
	}
	if (!next.tracks.empty()) {
		model::RecordOperation operation{ctx.song}; // at its end the kits follow their rows, and the table republishes
		for (const auto& pair : next.tracks) {
			restore(ctx, pair.key, pair.after);
		}
	}
	project_restored(ctx, next);
	return make_inverse<RecordPairs>(std::move(next), &ctx.song);
}

Error RecordPairs::refusal(Context& ctx) const {
	RecordStates own;
	RecordStates& states = ctx.record_states != nullptr ? *ctx.record_states : own;
	const bool ok =
	    judge(ctx, pairs_.outputs, states) && judge(ctx, pairs_.baselines, states) && judge(ctx, pairs_.tracks, states);
	return ok ? Error::NONE : Error::UNSPECIFIED;
}

std::size_t RecordPairs::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this);
	for (const auto& pair : pairs_.outputs) {
		bytes += sizeof(pair) + pair_bytes(pair);
	}
	for (const auto& pair : pairs_.baselines) {
		bytes += sizeof(pair) + pair_bytes(pair);
	}
	for (const auto& pair : pairs_.tracks) {
		bytes += sizeof(pair) + pair_bytes(pair);
	}
	// A hibernated drum a row it names keeps: the drum stays while this does
	for (const project::KitRowId id : held_) {
		bytes += sizeof(id) + song_->live.drum_hibernation.memory_bytes(id);
	}
	return bytes;
}

bool RecordPairs::absorb(ReversibleEdit& newer) {
	auto& pairs = static_cast<RecordPairs&>(newer); // only a RecordPairs has its merge key
	::Song* song = song_ != nullptr ? song_ : pairs.song_;
	if (song == nullptr) {
		return false;
	}
	try {
		fold(std::move(pairs.pairs_), *song);
	} catch (deluge::exception&) {
		return false;
	}
	return true;
}

void RecordPairs::fold(project::CapturedVersions newer, ::Song& song) {
	fold_into(pairs_.outputs, newer.outputs);
	fold_into(pairs_.baselines, newer.baselines);
	fold_into(pairs_.tracks, newer.tracks);
	hold_rows(song);
}

} // namespace deluge::edits
