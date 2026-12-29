#include "model/edits/instance_edits.h"
#include "model/edits/write_recorder.h"

#include "base/error.h"
#include "libdeluge/system.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/output.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "modulation/params/lane_publication.h"
#include "project/capture_stores.h"
#include "project/containers.h"
#include "project/shared.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::edits {

namespace {

/// @return The output that plays @p track, or nullptr.
[[nodiscard]] Output* output_of(Context& ctx, project::TrackId track) {
	return ctx.song.outputForId(std::to_underlying(track));
}

/// @brief The clip @p clip names: nullptr for none.
/// @return The clip, or nullopt when @p clip names one the song does not hold.
[[nodiscard]] std::optional<Clip*> clip_of(Context& ctx, std::optional<project::ClipId> clip) {
	if (!clip || std::to_underlying(*clip) == 0) {
		return nullptr;
	}
	Clip* found = ctx.song.clipForId(std::to_underlying(*clip));
	return found != nullptr ? std::optional{found} : std::nullopt;
}

/// @return @p clip's id in the records: 0 for none.
[[nodiscard]] project::ClipId record_clip(const Clip* clip) {
	return project::ClipId{clip != nullptr ? clip->id() : 0};
}

/// @return @p output's track record, or nullptr for an output with no id (the records hold none).
[[nodiscard]] const project::Track* record_of(const project::Topology& topology, const Output& output) {
	return output.id() ? topology.track(project::TrackId{*output.id()}) : nullptr;
}

// The instance store: each track's record (project::Track::instances) is the only store of its instances.

/// @return @p output's track record, made when the records have none for it yet (an output added since the last
///         refresh); nullptr for an output with no id.
[[nodiscard]] project::Track* record_of(Context& ctx, const Output& output) {
	const std::optional<uint32_t> id = output.id();
	if (!id) {
		return nullptr;
	}
	// The writer ends here, the capture frame holding the version it replaced: the record read through the pointer is
	// the live one, valid until its next write
	if (std::optional<project::RecordWriter<project::Track>> track = ctx.model.topology.write_track(
	        project::TrackId{*id}, deluge::edits::sink<deluge::project::TrackRecords>(ctx.model))) {
		return &**track;
	}
	(void)ctx.model.topology.add_track(project::Track{.id = project::TrackId{*id}, .device = {}, .instances = {}},
	                                   deluge::edits::sink<deluge::project::TrackRecords>(ctx.model),
	                                   deluge::edits::sink<deluge::project::TrackOrderRecord>(ctx.model));
	// Written once more, so a capture frame holds the empty track its undo goes back to
	return &**ctx.model.topology.write_track(project::TrackId{*id},
	                                         deluge::edits::sink<deluge::project::TrackRecords>(ctx.model));
}

/// @return The index of the instance @p id in @p record, or nullopt.
[[nodiscard]] std::optional<int32_t> index_in(const project::Track& record, project::InstanceId id) {
	for (int32_t i = 0; i < std::ssize(record.instances); ++i) {
		if (record.instances[i].id == id) {
			return i;
		}
	}
	return std::nullopt;
}

/// @return Whether @p pos keeps the instance at @p index in order among its neighbours in @p record.
[[nodiscard]] bool keeps_order(const project::Track& record, int32_t index, int32_t pos) {
	const bool after_previous = index == 0 || record.instances[index - 1].pos < pos;
	const bool before_next = index + 1 >= std::ssize(record.instances) || pos < record.instances[index + 1].pos;
	return after_previous && before_next;
}

/// @brief Inserts an instance in position order into @p record.
void store_insert(project::Track& record, project::Instance instance) {
	AudioExcludedSection section; // the render may read the records for an output the table does not hold yet
	record.instances.insert(instance);
}

/// @brief Erases the instance at @p index of @p record.
void store_erase(project::Track& record, int32_t index) {
	AudioExcludedSection section;
	record.instances.erase_at(index);
}

/// @brief Sets the instance at @p index of @p record: its position, length and clip, each when given.
void store_set(project::Track& record, int32_t index, std::optional<int32_t> pos, std::optional<int32_t> length,
               std::optional<Clip*> clip) {
	AudioExcludedSection section;
	project::Instance& instance = record.instances.write_at(index);
	if (pos) {
		instance.pos = *pos;
	}
	if (length) {
		instance.length = *length;
	}
	if (clip) {
		instance.clip = record_clip(*clip);
	}
}

} // namespace

project::Shared<project::Track> without_instances(const project::Track& track,
                                                  std::span<const project::InstanceId> ids) {
	project::Track kept = track;
	for (const project::InstanceId id : ids) {
		kept.instances.erase(id);
	}
	return project::Shared<project::Track>::make(std::move(kept));
}

bool holds_instance(const project::Topology& topology, const Output& output, project::InstanceId id) {
	const project::Track* record = record_of(topology, output);
	return record != nullptr && index_in(*record, id).has_value();
}

Error remove_instance_and_its_clip(Context& ctx, Output& output, project::InstanceId id, Action* step) {
	deluge::modulation::LaneOperation operation; // one structural change: published once both are gone
	const project::Track* record = record_of(ctx.model.topology, output);
	const std::optional<int32_t> at = record != nullptr ? index_in(*record, id) : std::nullopt;
	if (!at) {
		return Error::BUG;
	}
	const project::ClipId named = record->instances[*at].clip;
	Clip* clip = std::to_underlying(named) != 0 ? ctx.song.clipForId(std::to_underlying(named)) : nullptr;
	RemoveInstance edit{project::TrackId{output.id().value_or(0)}, id};
	if (const Error error = apply(ctx, edit, step); error != Error::NONE) {
		return error; // the instance stays, so its clip does too
	}
	ctx.song.deletingClipInstanceForClip(&output, clip, step, true);
	return Error::NONE;
}

namespace writes {

std::optional<project::InstanceId> insert(Context& ctx, Output& output, Clip* clip, int32_t pos, int32_t length) {
	model::RecordOperation operation{ctx.song};
	project::Track* record = record_of(ctx, output);
	if (record == nullptr) {
		return std::nullopt;
	}
	const project::InstanceId id = ctx.model.topology.mint_instance();
	store_insert(*record, project::Instance{.id = id, .clip = record_clip(clip), .pos = pos, .length = length});
	return id;
}

void erase(Context& ctx, Output& output, project::InstanceId id) {
	model::RecordOperation operation{ctx.song};
	if (!holds_instance(ctx.model.topology, output, id)) {
		return; // nothing to erase: the track is read, not copied
	}
	project::Track* record = record_of(ctx, output);
	if (const std::optional<int32_t> at = record != nullptr ? index_in(*record, id) : std::nullopt) {
		store_erase(*record, *at);
	}
}

void set(Context& ctx, Output& output, project::InstanceId id, int32_t length, std::optional<Clip*> clip) {
	model::RecordOperation operation{ctx.song};
	if (!holds_instance(ctx.model.topology, output, id)) {
		return; // nothing to set: the track is read, not copied
	}
	project::Track* record = record_of(ctx, output);
	if (const std::optional<int32_t> at = record != nullptr ? index_in(*record, id) : std::nullopt) {
		store_set(*record, *at, std::nullopt, length, clip);
	}
}

void erase_instances_of(Context& ctx, Output& output, const Clip& clip) {
	model::RecordOperation operation{ctx.song};
	const project::ClipId named = record_clip(&clip);
	const project::Track* const read = record_of(ctx.model.topology, output);
	if (read == nullptr || !std::ranges::contains(read->instances, named, &project::Instance::clip)) {
		return; // none of the clip's: the track is read, not copied
	}
	project::Track* record = record_of(ctx, output);
	if (record == nullptr) {
		return;
	}
	for (int32_t i = 0; i < std::ssize(record->instances);) {
		if (record->instances[i].clip == named) {
			store_erase(*record, i);
		}
		else {
			i++;
		}
	}
}

void clear(Context& ctx, Output& output) {
	model::RecordOperation operation{ctx.song};
	const project::Track* const read = record_of(ctx.model.topology, output);
	if (read == nullptr || read->instances.empty()) {
		return; // nothing to clear: the track is read, not copied
	}
	if (project::Track* record = record_of(ctx, output)) {
		AudioExcludedSection section;
		record->instances.clear();
	}
}

void swap(Context& ctx, Output& a, Output& b) {
	model::RecordOperation operation{ctx.song};
	a.loaded_instances.swap(b.loaded_instances); // a swap during a load: the instances the file held move too
	(void)record_of(ctx, a);                     // both made first: making one may move the other
	(void)record_of(ctx, b);
	project::Track* record_a = record_of(ctx, a);
	project::Track* record_b = record_of(ctx, b);
	if (record_a == nullptr || record_b == nullptr) {
		return;
	}
	AudioExcludedSection section;
	std::swap(record_a->instances, record_b->instances);
}

} // namespace writes

std::expected<Inverse, Error> AddInstance::apply(Context& ctx) {
	model::RecordOperation operation{ctx.song}; // the table republished before the render resumes
	Output* output = output_of(ctx, track_);
	const std::optional<Clip*> clip = clip_of(ctx, fields_.clip);
	project::Track* record = output != nullptr ? record_of(ctx, *output) : nullptr;
	if (record == nullptr || !clip) {
		return std::unexpected(Error::BUG);
	}
	const project::InstanceId id = ctx.model.topology.mint_instance();
	store_insert(*record,
	             project::Instance{.id = id, .clip = record_clip(*clip), .pos = fields_.pos, .length = fields_.length});
	id_ = id;
	return Inverse{};
}

std::expected<Inverse, Error> RemoveInstance::apply(Context& ctx) {
	model::RecordOperation operation{ctx.song}; // the table republished before the render resumes
	Output* output = output_of(ctx, track_);
	project::Track* record = output != nullptr ? record_of(ctx, *output) : nullptr;
	const std::optional<int32_t> index = record != nullptr ? index_in(*record, id_) : std::nullopt;
	if (!index) {
		return std::unexpected(Error::BUG);
	}
	store_erase(*record, *index);
	return Inverse{};
}

std::expected<Inverse, Error> MoveInstance::apply(Context& ctx) {
	model::RecordOperation operation{ctx.song}; // the table republished before the render resumes
	Output* from = output_of(ctx, from_);
	Output* to = output_of(ctx, to_);
	// Both records made first: making one may move the other
	for (Output* output : {from, to}) {
		if (output != nullptr) {
			(void)record_of(ctx, *output);
		}
	}
	project::Track* from_record = from != nullptr ? record_of(ctx, *from) : nullptr;
	project::Track* to_record = to != nullptr ? record_of(ctx, *to) : nullptr;
	const std::optional<int32_t> index = from_record != nullptr ? index_in(*from_record, id_) : std::nullopt;
	if (to_record == nullptr || !index) {
		return std::unexpected(Error::BUG);
	}
	const project::Instance moved = from_record->instances[*index];
	if (from_record == to_record && keeps_order(*from_record, *index, pos_)) {
		store_set(*from_record, *index, pos_, std::nullopt, std::nullopt);
		return Inverse{};
	}
	AudioExcludedSection section; // the render sees it gone from one place and in the other at once
	store_erase(*from_record, *index);
	store_insert(*to_record, project::Instance{.id = id_, .clip = moved.clip, .pos = pos_, .length = moved.length});
	return Inverse{};
}

std::expected<Inverse, Error> ResizeInstance::apply(Context& ctx) {
	model::RecordOperation operation{ctx.song}; // the table republished before the render resumes
	Output* output = output_of(ctx, track_);
	project::Track* record = output != nullptr ? record_of(ctx, *output) : nullptr;
	const std::optional<int32_t> index = record != nullptr ? index_in(*record, id_) : std::nullopt;
	if (!index) {
		return std::unexpected(Error::BUG);
	}
	store_set(*record, *index, std::nullopt, length_, std::nullopt);
	return Inverse{};
}

std::expected<Inverse, Error> SetInstanceClip::apply(Context& ctx) {
	model::RecordOperation operation{ctx.song}; // the table republished before the render resumes
	Output* output = output_of(ctx, track_);
	project::Track* record = output != nullptr ? record_of(ctx, *output) : nullptr;
	const std::optional<int32_t> index = record != nullptr ? index_in(*record, id_) : std::nullopt;
	const std::optional<Clip*> clip = clip_of(ctx, clip_);
	if (!index || !clip) {
		return std::unexpected(Error::BUG);
	}
	store_set(*record, *index, std::nullopt, length_, *clip);
	return Inverse{};
}

std::expected<Inverse, Error> ShiftInstances::apply(Context& ctx) {
	model::RecordOperation operation{ctx.song}; // the table republished before the render resumes
	Output* output = output_of(ctx, track_);
	project::Track* record = output != nullptr ? record_of(ctx, *output) : nullptr;
	if (record == nullptr) {
		return std::unexpected(Error::BUG);
	}
	project::model_vector<int32_t> indices;
	if (ids_) {
		for (const project::InstanceId id : *ids_) {
			const std::optional<int32_t> index = index_in(*record, id);
			if (!index) {
				return std::unexpected(Error::BUG);
			}
			indices.push_back(*index);
		}
	}
	else {
		const auto first = std::ranges::lower_bound(record->instances, from_, {}, &project::Instance::pos);
		for (int32_t i = static_cast<int32_t>(first - record->instances.begin()); i < std::ssize(record->instances);
		     ++i) {
			indices.push_back(i);
		}
	}
	AudioExcludedSection section; // the render walks the arrangement's instances: the whole run moves at once
	for (const int32_t index : indices) {
		store_set(*record, index, record->instances[index].pos + amount_, std::nullopt, std::nullopt);
	}
	return Inverse{};
}

} // namespace deluge::edits
