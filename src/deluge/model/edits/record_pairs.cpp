#include "model/edits/record_pairs.h"
#include "base/function_ref.h"
#include "model/edits/edit.h"
#include "model/edits/lane_states.h"
#include "model/edits/record_states.h"
#include "project/clip_mode.h"

#include "base/error.h"
#include "model/action/action.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/record_projection.h"
#include "model/edits/record_states.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/kit_reconciler.h"
#include "model/song/song.h"
#include "plugin/types/param.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/containers.h"
#include "project/doc_audio_clip.h"
#include "project/doc_note_row.h"
#include "project/fx_chain.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/note_address.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/parts.h"
#include "project/preset_baselines.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/unrecorded.h"
#include "util/exceptions.h"

import std.compat;
import deluge.project.step_retain;

namespace deluge::edits {

namespace {

/// @brief A record of parts (parts.h): one restore3 and changed_bytes take.
template <class T>
concept has_parts = requires(const T& record) { record.parts(); };

/// @return Whether @p a and @p b hold one value: by same_as() where a record compares more than == does (a note row's
///         notes), else by ==.
template <class T>
[[nodiscard]] bool same_value(const T& a, const T& b) {
	if constexpr (requires { a.same_as(b); }) {
		return a.same_as(b);
	}
	else {
		return a == b;
	}
}

/// How many lenient put-back scopes are open, and how many records or parts changed since have stood under one.
uint32_t lenient_depth = 0;
uint32_t lenient_kept = 0;

/// @return What a lenient put-back leaves a record holding @p live as, the step's versions @p before and @p after:
///         the strict outcome where there is one, else @p live with each part the step changed and nothing changed
///         since taken back (a record of no parts, or one made or erased by the step, stays as it is).
template <class T>
[[nodiscard]] project::Shared<T> lenient_outcome(const project::Shared<T>& before, const project::Shared<T>& after,
                                                 const project::Shared<T>& live);

/// @return What a record holding @p live goes back to by @p before and @p after: @p before where it holds @p after
///         (or already holds @p before), by value, else @p live with the parts the step changed taken back; none for a
///         clash.
template <class T>
[[nodiscard]] std::optional<project::Shared<T>>
outcome(const project::Shared<T>& before, const project::Shared<T>& after, const project::Shared<T>& live);

template <class T>
[[nodiscard]] project::Shared<T> lenient_outcome(const project::Shared<T>& before, const project::Shared<T>& after,
                                                 const project::Shared<T>& live) {
	if (std::optional<project::Shared<T>> strict = outcome(before, after, live)) {
		return std::move(*strict);
	}
	++lenient_kept;
	if constexpr (has_parts<T>) {
		if (before && after && live) {
			return project::Shared<T>::make(project::put_back3(*before, *after, *live));
		}
	}
	return live;
}

template <class T>
[[nodiscard]] std::optional<project::Shared<T>>
outcome(const project::Shared<T>& before, const project::Shared<T>& after, const project::Shared<T>& live) {
	// A record written since to the value it held is at that version still (a write that copied and changed nothing)
	const auto holds = [&](const project::Shared<T>& version) {
		return live == version || (live && version && same_value(*live, *version));
	};
	if (holds(after) || holds(before)) {
		return before;
	}
	if (!before || !after || !live) {
		return std::nullopt; // made or erased by the step, and changed since
	}
	if constexpr (has_parts<T>) {
		std::expected<T, project::RestoreClash> restored = project::restore3(*before, *after, *live);
		if (!restored) {
			return std::nullopt;
		}
		return project::Shared<T>::make(std::move(*restored));
	}
	else {
		return std::nullopt; // a record of no parts: any change since clashes
	}
}

/// @return Whether @p key may go back to @p back, the step's pairs being @p pairs: by Follow<S>::admits_among where a
///         store judges a record beside the others the step puts back, else by Follow<S>::admits.
template <class S>
[[nodiscard]] bool admitted(const Context& ctx, const typename S::Key& key,
                            const project::Shared<typename S::Record>& back, const project::PairsOf<S>& pairs) {
	if constexpr (requires { Follow<S>::admits_among(ctx, key, back, pairs); }) {
		return Follow<S>::admits_among(ctx, key, back, pairs);
	}
	else {
		return Follow<S>::admits(ctx, key, back);
	}
}

/// @return Why @p key may not go back to @p back, the step's pairs being @p pairs: Error::TooManyPatchCables where it
///         leaves a set past a voice's routes (Follow<S>::fits), Error::UNSPECIFIED where the store refuses it
///         (admitted), else Error::NONE.
template <class S>
[[nodiscard]] Error admission(const Context& ctx, const typename S::Key& key,
                              const project::Shared<typename S::Record>& back, const project::PairsOf<S>& pairs) {
	if constexpr (requires { Follow<S>::fits(ctx, key, back, pairs); }) {
		if (!Follow<S>::fits(ctx, key, back, pairs)) {
			return Error::TooManyPatchCables;
		}
	}
	return admitted<S>(ctx, key, back, pairs) ? Error::NONE : Error::UNSPECIFIED;
}

/// @return What @p pair's record holds once it goes back to @p back from @p now: by Follow<S>::settled_after where a
///         store's put-back reads the version the pair's step left, else by Follow<S>::settled.
template <class S>
[[nodiscard]] project::Shared<typename S::Record>
settled_by(const Context& ctx, const typename project::PairsOf<S>::value_type& pair,
           project::Shared<typename S::Record> back, const project::Shared<typename S::Record>& now) {
	if constexpr (requires { Follow<S>::settled_after(ctx, pair.key, std::move(back), now, pair.after); }) {
		return Follow<S>::settled_after(ctx, pair.key, std::move(back), now, pair.after);
	}
	else {
		return Follow<S>::settled(ctx, pair.key, std::move(back), now);
	}
}

/// @brief Each pair of @p pairs, its outcome in @p ctx: the version the record goes back to, and the one it holds
///        now. False for a clash.
template <class S>
[[nodiscard]] bool outcomes(const Context& ctx, const project::PairsOf<S>& pairs, project::PairsOf<S>& out) {
	out.reserve(pairs.size());
	for (const auto& pair : pairs) {
		project::Shared<typename S::Record> now = S::live(ctx.model, pair.key);
		const project::Shared<typename S::Record> judged = Follow<S>::judged(ctx, pair.key, now, pair.after);
		std::optional<project::Shared<typename S::Record>> back =
		    lenient_depth > 0 ? std::optional{lenient_outcome(pair.before, pair.after, judged)}
			                  : outcome(pair.before, pair.after, judged);
		if (back && lenient_depth > 0 && admission<S>(ctx, pair.key, *back, pairs) != Error::NONE) {
			++lenient_kept;
			back = now; // a put-back the record cannot take: it stands
		}
		if (!back || admission<S>(ctx, pair.key, *back, pairs) != Error::NONE) {
			return false;
		}
		project::Shared<typename S::Record> settled = settled_by<S>(ctx, pair, std::move(*back), now);
		// A record the revert leaves as it found it (a step's other record already put it there) holds nothing for
		// the way back
		if (now == settled || (now && settled && project::same_record<S>(*now, *settled))) {
			continue;
		}
		out.push_back({.key = pair.key, .before = std::move(now), .after = std::move(settled)});
	}
	return true;
}

/// @brief Judges each pair of @p pairs against what @p states says its record will hold (the live record where it
///        says nothing), writing what this revert leaves back into @p states. False for a clash.
template <class S>
[[nodiscard]] Error judge(const Context& ctx, const project::PairsOf<S>& pairs, RecordStates& states) {
	for (const auto& pair : pairs) {
		const project::Shared<typename S::Record>* held = states.find<S>(pair.key);
		const project::Shared<typename S::Record> current = held != nullptr ? *held : S::live(ctx.model, pair.key);
		std::optional<project::Shared<typename S::Record>> back =
		    outcome(pair.before, pair.after, Follow<S>::judged(ctx, pair.key, current, pair.after));
		if (!back) {
			return Error::UNSPECIFIED;
		}
		if (const Error refused = admission<S>(ctx, pair.key, *back, pairs); refused != Error::NONE) {
			return refused;
		}
		states.set<S>(pair.key, Follow<S>::settled(ctx, pair.key, std::move(*back), current));
	}
	return Error::NONE;
}

/// @return The bytes a version of a record of no parts holds: the record, and the entries its list holds.
[[nodiscard]] std::size_t whole_bytes(const project::Shared<project::FxChain>& version) {
	return version ? sizeof(project::FxChain) + version->slots.capacity() * sizeof(project::FxSlot) : 0;
}
[[nodiscard]] std::size_t whole_bytes(const project::Shared<project::TrackOrder>& version) {
	return version ? sizeof(project::TrackOrder) + version->capacity() * sizeof(project::TrackId) : 0;
}
[[nodiscard]] std::size_t whole_bytes(const project::Shared<project::MappingTable::Entries>& version) {
	return version ? sizeof(project::MappingTable::Entries) + version->capacity() * sizeof(project::Mapping) : 0;
}
[[nodiscard]] std::size_t whole_bytes(const project::Shared<project::DocClipMode>& version) {
	return version ? sizeof(project::DocClipMode) : 0;
}
[[nodiscard]] std::size_t whole_bytes(const project::Shared<project::ClipPlace>& version) {
	return version ? sizeof(project::ClipPlace) : 0;
}
[[nodiscard]] std::size_t whole_bytes(const project::Shared<project::TakeMark>& version) {
	return version ? sizeof(project::TakeMark) : 0;
}
[[nodiscard]] std::size_t whole_bytes(const project::Shared<project::RowOrder>& version) {
	return version ? sizeof(project::RowOrder) + version->heap_bytes() : 0;
}
/// @return The bytes a lane's nodes version holds.
[[nodiscard]] std::size_t nodes_bytes(const project::LaneVersion& version) {
	return sizeof(project::LaneNodes) + (version->nodes.capacity() * sizeof(project::RelativeParamNode));
}

/// @return The bytes @p pair holds that its two versions do not share.
template <class Key, class T>
[[nodiscard]] std::size_t pair_bytes(const project::VersionPair<Key, T>& pair) {
	if constexpr (std::is_same_v<T, project::DocAutoParam>) {
		// A lane: each side and its nodes, a nodes version both sides share counted once
		std::size_t bytes = 0;
		if (pair.before) {
			bytes += sizeof(T) + nodes_bytes(pair.before->version());
		}
		if (pair.after) {
			bytes += sizeof(T);
			if (!pair.before || pair.before->version() != pair.after->version()) {
				bytes += nodes_bytes(pair.after->version());
			}
		}
		return bytes;
	}
	else if constexpr (has_parts<T>) {
		if (pair.before && pair.after) {
			return project::changed_bytes(*pair.before, *pair.after);
		}
		return pair.before || pair.after ? sizeof(T) : 0;
	}
	else {
		// A record of no parts: each version is whole
		return whole_bytes(pair.before) + whole_bytes(pair.after);
	}
}

/// @return Whether a pair whose before is @p before goes on from one whose after is @p after: the same version, or one
///         of the same value (a note row's shared chunks by pointer, the rest by value).
template <class S>
[[nodiscard]] bool continues(const project::Shared<typename S::Record>& after,
                             const project::Shared<typename S::Record>& before) {
	if (after == before) {
		return true;
	}
	if (!after || !before) {
		return false;
	}
	if constexpr (requires { S::same(*after, *before); }) {
		return S::same(*after, *before);
	}
	else {
		return same_value(*after, *before);
	}
}

/// @brief Takes @p newer into @p into: a record in both keeps @p into's before and takes @p newer's after, by @p rule
///        (FoldRule::Continues: where @p newer's before goes on from @p into's after). What it does not take goes to
///        @p rest.
template <class S>
void fold_into(project::PairsOf<S>& into, project::PairsOf<S>& newer, FoldRule rule, project::PairsOf<S>& rest) {
	using Pair = std::ranges::range_value_t<project::PairsOf<S>>;
	for (auto& pair : newer) {
		const auto held = std::ranges::find(into, pair.key, &Pair::key);
		if (held == into.end()) {
			into.push_back(std::move(pair));
		}
		else if (rule == FoldRule::Always || continues<S>(held->after, pair.before)) {
			held->after = std::move(pair.after);
		}
		else {
			rest.push_back(std::move(pair));
		}
	}
	std::erase_if(into, [](const auto& pair) { return pair.before == pair.after; });
}

/// @return @p table moved as a save moved its owner's baselines from @p before to @p after: each param, route amount
///         and CC by the save's difference, saturating; a route's polarity the save changed takes the save's. A CC or
///         route the save leaves out (one it took to 0) is left out where it moves to 0, as the save keeps it.
project::DocBaselines moved_by(project::DocBaselines table, const project::DocBaselines& before,
                               const project::DocBaselines& after) {
	const auto saturated = [](int64_t value) {
		return static_cast<int32_t>(
		    std::clamp<int64_t>(value, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max()));
	};
	const auto move_values = [&](auto& into, const auto& from, const auto& to, bool drops_zero) {
		const auto value_in = [](const auto& map, const auto& key) {
			const auto found = map.find(key);
			return found != map.end() ? int64_t{found->second} : int64_t{0};
		};
		const auto move_key = [&](const auto& key) {
			if (const int64_t moved = value_in(to, key) - value_in(from, key); moved != 0) {
				into[key] = saturated(value_in(into, key) + moved);
			}
		};
		for (const auto& [key, value] : from) {
			move_key(key);
			if (drops_zero && !to.contains(key) && value_in(into, key) == 0) {
				into.erase(key);
			}
		}
		for (const auto& [key, value] : to) {
			if (!from.contains(key)) {
				move_key(key);
			}
		}
	};
	move_values(table.params, before.params, after.params, false); // a param keeps its entry at 0
	move_values(table.ccs, before.ccs, after.ccs, true);
	const auto route_in = [](const auto& routes, plugin::ParamId id) {
		const auto found = routes.find(id);
		return found != routes.end() ? found->second : project::RouteBaseline{};
	};
	const auto move_route = [&](plugin::ParamId id) {
		const project::RouteBaseline from = route_in(before.routes, id);
		const project::RouteBaseline to = route_in(after.routes, id);
		project::RouteBaseline route = route_in(table.routes, id);
		route.amount = saturated(int64_t{route.amount} + int64_t{to.amount} - from.amount);
		if (from.polarity != to.polarity) {
			route.polarity = to.polarity;
		}
		if (route.amount == 0 && !after.routes.contains(id)) {
			table.routes.erase(id);
		}
		else if (from != to) {
			table.routes[id] = route;
		}
	};
	for (const auto& [id, route] : before.routes) {
		move_route(id);
	}
	for (const auto& [id, route] : after.routes) {
		if (!before.routes.contains(id)) {
			move_route(id);
		}
	}
	return table;
}

/// @return What each baseline of @p table, moved as a save moved its owner's from @p before to @p after (moved_by),
///         cannot hold in an int32: the rest past the rail it saturates at. The owner is left for the caller.
std::vector<BaselineOverflow> overflow_of(const project::DocBaselines& table, const project::DocBaselines& before,
                                          const project::DocBaselines& after) {
	std::vector<BaselineOverflow> overflow;
	const auto rest_of = [](int64_t moved) {
		return moved
		       - std::clamp<int64_t>(moved, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max());
	};
	const auto value_in = [](const auto& map, const auto& key) {
		const auto found = map.find(key);
		return found != map.end() ? int64_t{found->second} : int64_t{0};
	};
	const auto amount_in = [](const auto& routes, plugin::ParamId id) {
		const auto found = routes.find(id);
		return found != routes.end() ? int64_t{found->second.amount} : int64_t{0};
	};
	const auto note = [&](project::ParamSpace space, plugin::ParamId id, int64_t held, int64_t from, int64_t to) {
		if (const int64_t rest = rest_of(held + to - from); rest != 0) {
			overflow.push_back({.space = space, .id = id, .rest = rest});
		}
	};
	const auto each_key = [](const auto& from, const auto& to, const auto& visit) {
		for (const auto& [key, value] : from) {
			visit(key);
		}
		for (const auto& [key, value] : to) {
			if (!from.contains(key)) {
				visit(key);
			}
		}
	};
	each_key(before.params, after.params, [&](plugin::ParamId id) {
		note(project::ParamSpace::ENGINE, id, value_in(table.params, id), value_in(before.params, id),
		     value_in(after.params, id));
	});
	each_key(before.ccs, after.ccs, [&](uint8_t cc) {
		note(project::ParamSpace::MIDI_CC, plugin::ParamId{cc}, value_in(table.ccs, cc), value_in(before.ccs, cc),
		     value_in(after.ccs, cc));
	});
	each_key(before.routes, after.routes, [&](plugin::ParamId id) {
		note(project::ParamSpace::ENGINE, id, amount_in(table.routes, id), amount_in(before.routes, id),
		     amount_in(after.routes, id));
	});
	return overflow;
}

} // namespace

RecordPairs::RecordPairs(project::CapturedVersions pairs, ::Song* song) : pairs_{std::move(pairs)} {
	count();
	if (song != nullptr) {
		retain(*song);
	}
}

void RecordPairs::drop_passed_drums(const ::Song& song) {
	const auto named_by_tracks = [&](project::KitRowId id) {
		return std::ranges::any_of(pairs_.of<project::TrackRecords>(), [&](const auto& pair) {
			return std::ranges::any_of(std::array{&pair.before, &pair.after}, [&](const auto* version) {
				return *version && (*version)->device.kit
				       && std::ranges::contains((*version)->device.kit->rows, id, &project::KitRow::id);
			});
		});
	};
	std::erase_if(pairs_.of<project::DrumRecords>(), [&](const auto& pair) {
		const project::KitRowId id{pair.key};
		return !pair.before && song.live.drum_hibernation.holds(id) && !named_by_tracks(id);
	});
}

void RecordPairs::drop_pairs_of_clips(std::span<const project::ClipId> clips) {
	std::erase_if(pairs_.of<project::NoteRowRecords>(),
	              [&](const auto& pair) { return std::ranges::contains(clips, pair.key.clip); });
	std::erase_if(pairs_.of<project::ClipFieldRecords>(),
	              [&](const auto& pair) { return std::ranges::contains(clips, project::ClipId{pair.key}); });
	count();
}

namespace {

/// @return The clip a clip-keyed store's @p key is of.
template <class Key>
[[nodiscard]] project::ClipId clip_of(const Key& key) {
	if constexpr (std::is_same_v<Key, project::NoteRowAddress>) {
		return key.clip;
	}
	else {
		return project::ClipId{key};
	}
}

/// Calls @p visit with each store keyed by a clip: its place, mode, audio, fields, rows and clip params.
template <class Visit>
void for_each_clip_store(Visit&& visit) {
	visit(project::ClipPlaceRecords{});
	visit(project::ClipModeRecords{});
	visit(project::AudioClipRecords{});
	visit(project::ClipFieldRecords{});
	visit(project::NoteRowRecords{});
	visit(project::ClipParamRecords{});
}

} // namespace

bool RecordPairs::holds_pairs_of(project::ClipId clip) const {
	bool holds = false;
	for_each_clip_store([&]<class S>(S /*store*/) {
		holds =
		    holds || std::ranges::any_of(pairs_.of<S>(), [&](const auto& pair) { return clip_of(pair.key) == clip; });
	});
	return holds;
}

void RecordPairs::take_clips_of(RecordPairs& newer) {
	std::vector<project::ClipId> clips;
	for (const auto& pair : pairs_.of<project::ClipPlaceRecords>()) {
		clips.push_back(pair.key);
	}
	if (clips.empty()) {
		return;
	}
	bool taken = false;
	for_each_clip_store([&]<class S>(S /*store*/) {
		auto& theirs = newer.pairs_.of<S>();
		project::PairsOf<S> moving;
		for (auto& pair : theirs) {
			if (std::ranges::contains(clips, clip_of(pair.key))) {
				moving.push_back(std::move(pair));
			}
		}
		if (moving.empty()) {
			return;
		}
		std::erase_if(theirs, [&](const auto& pair) { return std::ranges::contains(clips, clip_of(pair.key)); });
		project::PairsOf<S> unused; // FoldRule::Always takes every pair: none is left over
		fold_into<S>(pairs_.of<S>(), moving, FoldRule::Always, unused);
		taken = true;
	});
	if (!taken) {
		return;
	}
	count();
	newer.count();
	if (song_ != nullptr) {
		retain(*song_);
	}
	if (newer.song_ != nullptr) {
		newer.retain(*newer.song_);
	}
}

void RecordPairs::retain(::Song& song) {
	retain_.take(project::StepRetain{song.live.retains, pairs_}); // retains first: a key both name stays retained
	song_ = &song;
}

void RecordPairs::files_needed(std::vector<std::string>& into) const {
	for (const auto& pair : pairs_.of<project::AudioClipRecords>()) {
		if (pair.before && !pair.before->file_path.empty()) {
			into.push_back(pair.before->file_path); // apply restores each pair's before
		}
	}
}

std::expected<Inverse, Error> RecordPairs::apply(Context& ctx) {
	project::CapturedVersions next;
	try {
		bool clash = false;
		project::for_each_store(project::CapturedStores{}, [&]<class S>(S /*store*/) {
			clash = clash || !outcomes<S>(ctx, pairs_.of<S>(), next.of<S>());
		});
		if (clash) {
			return std::unexpected(Error::BUG); // the step's pre-check refuses a clash first
		}
	} catch (deluge::exception&) {
		return std::unexpected(Error::INSUFFICIENT_RAM); // nothing changed
	}
	try {
		restore_and_follow(ctx, next);
	} catch (deluge::exception&) {
		// Part restored, with no room for the rest: no step can walk back over it (the empty inverse breaks the
		// history). The feed is given nothing: no follower hears what was restored before the throw
		return Inverse{};
	}
	Inverse back = make_inverse<RecordPairs>(std::move(next), &ctx.song);
	if (back && leads_) {
		static_cast<RecordPairs&>(*back).set_leads(); // first again the other way
	}
	if (back && lanes_) {
		static_cast<RecordPairs&>(*back).set_lanes(); // the step's lane record still
	}
	return back;
}

void RecordPairs::end_baselines(const project::Baselines& from, project::Baselines& into) const {
	const project::DefaultWriteScope record_scope{
	    project::LaneWrite::Fresh}; // a copy of the baselines being built for a check
	for (const auto& pair : pairs_.of<project::BaselineRecords>()) {
		const project::Shared<project::DocBaselines> now =
		    into.by_owner.contains(pair.key) ? into.by_owner.version(pair.key) : from.by_owner.version(pair.key);
		if (std::optional<project::Shared<project::DocBaselines>> back = outcome(pair.before, pair.after, now)) {
			into.by_owner.restore(pair.key, std::move(*back), project::kUnrecorded);
		}
	}
}

std::vector<BaselineOverflow> RecordPairs::keep_baselines(const project::OwnerId& owner,
                                                          const project::DocBaselines& before,
                                                          const project::DocBaselines& after) {
	std::vector<BaselineOverflow> overflow;
	for (auto& pair : pairs_.of<project::BaselineRecords>()) {
		if (pair.key != owner) {
			continue;
		}
		if (pair.before) {
			for (BaselineOverflow& rest : overflow_of(*pair.before, before, after)) {
				rest.owner = owner;
				overflow.push_back(rest);
			}
		}
		for (project::Shared<project::DocBaselines>* version : {&pair.before, &pair.after}) {
			if (*version) {
				*version = project::Shared<project::DocBaselines>::make(moved_by(**version, before, after));
			}
		}
	}
	count();
	return overflow;
}

bool RecordPairs::shift_lane_before(const project::ParamAddress& address, int64_t shift) {
	auto& lanes = pairs_.of<project::ParamLaneRecords>();
	const auto held = std::ranges::find(lanes, address, &project::PairsOf<project::ParamLaneRecords>::value_type::key);
	if (held == lanes.end()) {
		return false;
	}
	if (held->before && shift != 0) {
		project::DocAutoParam moved = *held->before;
		moved.clip_offset = project::add_saturating(moved.clip_offset, shift);
		held->before = project::Shared<project::DocAutoParam>::make(std::move(moved));
		count();
	}
	return true;
}

namespace {

/// @brief Each version @p pairs holds under @p key takes the save's move from @p before to @p after.
template <class Key>
void keep_managers(project::model_vector<project::VersionPair<Key, project::DocParamManager>>& pairs, const Key& key,
                   const project::DocBaselines& before, const project::DocBaselines& after) {
	for (auto& pair : pairs) {
		if (!(pair.key == key)) {
			continue;
		}
		for (project::Shared<project::DocParamManager>* version : {&pair.before, &pair.after}) {
			if (*version) {
				project::DocParamManager moved = **version;
				project::keep_values(moved, before, after);
				*version = project::Shared<project::DocParamManager>::make(std::move(moved));
			}
		}
	}
}

} // namespace

void RecordPairs::keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
                              const project::DocBaselines& after) {
	if (set.owner.kind == project::OwnerId::Kind::CLIP) {
		keep_managers(pairs_.of<project::ClipParamRecords>(), set.owner.id, before, after);
	}
	else {
		keep_managers(pairs_.of<project::BackedParamRecords>(),
		              project::BackedParamKey{.owner = set.owner, .clip_id = set.clip_id}, before, after);
	}
	// A lane of the set holds its offset over the baseline it moves from: it takes the lane's own shift, so its value
	// stays (the nodes, offsets from its clip value, are shared)
	for (auto& pair : pairs_.of<project::ParamLaneRecords>()) {
		if (!(project::OwnerKey::of(pair.key) == set)) {
			continue;
		}
		const int64_t shift = int64_t{project::baseline_in(before, pair.key.space, pair.key.id)}
		                      - int64_t{project::baseline_in(after, pair.key.space, pair.key.id)};
		for (project::Shared<project::DocAutoParam>* version : {&pair.before, &pair.after}) {
			if (*version && shift != 0) {
				project::DocAutoParam moved = **version;
				moved.clip_offset = project::add_saturating(moved.clip_offset, shift);
				*version = project::Shared<project::DocAutoParam>::make(std::move(moved));
			}
		}
	}
	count();
}

Error RecordPairs::refusal(Context& ctx) const {
	if (lenient_depth > 0) {
		return Error::NONE; // a lenient put-back refuses nothing
	}
	RecordStates own;
	RecordStates& states = ctx.record_states != nullptr ? *ctx.record_states : own;
	// A lane a newer record of the step changes (another lane record) is judged as that record's revert
	// leaves it: at this pair's after or before where it names one of their nodes' ids
	const auto& lanes = pairs_.of<project::ParamLaneRecords>();
	if (ctx.lane_states != nullptr) {
		for (const auto& pair : lanes) {
			const LaneStates::Held* held = ctx.lane_states->find(pair.key);
			if (held == nullptr || !held->id || states.find<project::ParamLaneRecords>(pair.key) != nullptr) {
				continue;
			}
			if (pair.after && pair.after->node_state() == *held->id) {
				states.set<project::ParamLaneRecords>(pair.key, pair.after);
			}
			else if (pair.before && pair.before->node_state() == *held->id) {
				states.set<project::ParamLaneRecords>(pair.key, pair.before);
			}
		}
	}
	Error refused = Error::NONE;
	project::for_each_store(project::CapturedStores{}, [&]<class S>(S /*store*/) {
		if (refused == Error::NONE) {
			refused = judge<S>(ctx, pairs_.of<S>(), states);
		}
	});
	const bool ok = refused == Error::NONE;
	// An older lane record of the step is judged by the lane as these pairs leave it
	if (ok && ctx.lane_states != nullptr) {
		for (const auto& pair : lanes) {
			if (const project::Shared<project::DocAutoParam>* left = states.find<project::ParamLaneRecords>(pair.key)) {
				ctx.lane_states->set(pair.key, *left ? std::optional{(*left)->node_state()} : std::nullopt);
			}
		}
	}
	return refused;
}

void RecordPairs::count() noexcept {
	std::size_t bytes = 0;
	project::for_each_store(project::CapturedStores{}, [&]<class S>(S /*store*/) {
		for (const auto& pair : pairs_.of<S>()) {
			bytes += sizeof(pair) + pair_bytes(pair);
		}
	});
	pair_bytes_ = bytes;
}

std::size_t RecordPairs::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this) + pair_bytes_;
	// The records of a drum a row it retains names: they stay while this does (the drum itself is not kept)
	for (const project::KitRowId id : retain_.drums()) {
		bytes += sizeof(id) + song_->live.drum_hibernation.record_bytes(*song_, id);
	}
	// An output a track it makes or erases names: it stays while this does
	for (const project::TrackId id : retain_.tracks()) {
		bytes += sizeof(id) + song_->live.parked.memory_bytes(id);
	}
	// A clip a place it makes or erases names: kept unlisted while this does
	for (const project::ClipId id : retain_.clips()) {
		bytes += sizeof(id) + song_->live.unlisted_clips.memory_bytes(id);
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
		static_cast<void>(fold(std::move(pairs.pairs_), *song)); // FoldRule::Always takes every pair
	} catch (deluge::exception&) {
		return false;
	}
	return true;
}

project::CapturedVersions RecordPairs::fold(project::CapturedVersions newer, ::Song& song, FoldRule rule) {
	project::CapturedVersions rest;
	project::for_each_store(project::CapturedStores{}, [&]<class S>(S /*store*/) {
		fold_into<S>(pairs_.of<S>(), newer.of<S>(), rule, rest.of<S>());
	});
	drop_passed_drums(song);
	count();
	retain(song);
	return rest;
}

void RecordPairs::rebase(const Context& ctx) {
	project::for_each_store(project::CapturedStores{}, [&]<class S>(S /*store*/) {
		for (auto& pair : pairs_.of<S>()) {
			project::Shared<typename S::Record> now = S::live(ctx.model, pair.key);
			if (now == pair.after) {
				continue;
			}
			if constexpr (has_parts<typename S::Record>) {
				if (pair.before && pair.after && now) {
					pair.before =
					    project::Shared<typename S::Record>::make(project::put_back3(*pair.before, *pair.after, *now));
				}
			}
			pair.after = std::move(now);
		}
	});
	count();
}

LenientPutBack::LenientPutBack() noexcept : kept_at_open_{lenient_kept} {
	++lenient_depth;
}

LenientPutBack::~LenientPutBack() {
	--lenient_depth;
}

bool LenientPutBack::kept() const noexcept {
	return lenient_kept != kept_at_open_;
}

bool LenientPutBack::active() noexcept {
	return lenient_depth > 0;
}

void LenientPutBack::note_stood() noexcept {
	++lenient_kept;
}

void for_each_row_pair(
    const Action& step,
    deluge::base::function_ref<void(const project::PairsOf<project::NoteRowRecords>::value_type&)> visit) {
	for (const Consequence* c = step.firstConsequence; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const ReversibleEdit* inverse = static_cast<const ConsequenceEdit*>(c)->inverse();
		if (inverse == nullptr || inverse->merge_key() != MergeKey::RECORD_PAIRS) {
			continue;
		}
		for (const auto& pair : static_cast<const RecordPairs*>(inverse)->pairs().of<project::NoteRowRecords>()) {
			visit(pair);
		}
	}
}

const project::PairsOf<project::TakeRecords>::value_type* take_pair_of(const Action& step,
                                                                       const project::TakeKey& key) {
	for (const Consequence* c = step.firstConsequence; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const ReversibleEdit* inverse = static_cast<const ConsequenceEdit*>(c)->inverse();
		if (inverse == nullptr || inverse->merge_key() != MergeKey::RECORD_PAIRS) {
			continue;
		}
		const project::PairsOf<project::TakeRecords>& takes =
		    static_cast<const RecordPairs*>(inverse)->pairs().of<project::TakeRecords>();
		if (const auto it = std::ranges::find(takes, key, [](const auto& pair) { return pair.key; });
		    it != takes.end()) {
			return &*it;
		}
	}
	return nullptr;
}

const project::PairsOf<project::TakeRecords>::value_type* sole_take_of(const Action& step, project::ClipId clip) {
	const Consequence* const only = step.firstConsequence;
	if (only == nullptr || only->next != nullptr || only->type != Consequence::CONSEQUENCE_EDIT) {
		return nullptr;
	}
	const ReversibleEdit* inverse = static_cast<const ConsequenceEdit*>(only)->inverse();
	if (inverse == nullptr || inverse->merge_key() != MergeKey::RECORD_PAIRS) {
		return nullptr;
	}
	const project::CapturedVersions& pairs = static_cast<const RecordPairs*>(inverse)->pairs();
	const project::PairsOf<project::TakeRecords>& takes = pairs.of<project::TakeRecords>();
	if (takes.size() != 1 || takes.front().key != project::TakeKey{.kind = project::TakeKind::Take, .clip = clip}) {
		return nullptr;
	}
	bool alone = true;
	project::for_each_store(project::CapturedStores{}, [&]<class S>(S /*store*/) {
		if constexpr (!std::is_same_v<S, project::TakeRecords>) {
			alone = alone && pairs.of<S>().empty();
		}
	});
	return alone ? &takes.front() : nullptr;
}

void drop_pairs_of_clips(Action& step, std::span<const project::ClipId> clips) {
	for (Consequence* c = step.firstConsequence; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		ReversibleEdit* inverse = static_cast<ConsequenceEdit*>(c)->inverse();
		if (inverse != nullptr && inverse->merge_key() == MergeKey::RECORD_PAIRS) {
			static_cast<RecordPairs*>(inverse)->drop_pairs_of_clips(clips);
		}
	}
}

const project::DocNoteRow* row_before(const Action& step, const project::NoteRowAddress& address) {
	const project::DocNoteRow* before = nullptr;
	for_each_row_pair(step, [&](const auto& pair) {
		if (pair.key == address) {
			before = pair.before ? &*pair.before : nullptr; // an older record's overrides: the last found is oldest
		}
	});
	return before;
}

} // namespace deluge::edits
