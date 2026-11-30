#include "model/edits/instance_edits.h"

#include "libdeluge/system.h"
#include "model/clip/clip.h"
#include "model/clip/clip_instance.h"
#include "model/output.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/instance_table.h"
#include "modulation/params/lane_publication.h"
#include "project/song.h"
#include "project/topology/topology.h"

#include <iterator>
#include <utility>

namespace deluge::edits {

std::optional<int32_t> instance_index(const Output& output, project::InstanceId id) {
	for (int32_t i = 0; i < std::ssize(output.clipInstances); ++i) {
		if (output.clipInstances[i].id == id) {
			return i;
		}
	}
	return std::nullopt;
}

project::InstanceId ensure_instance_id(project::Topology& topology, ClipInstance& instance) {
	if (!instance.id) {
		// A placement since the last refresh, already noted: the refresh reads the id it carries from here on
		AudioExcludedSection section;
		instance.id = topology.mint_instance();
	}
	return *instance.id;
}

Error remove_instance_and_its_clip(Context& ctx, Output& output, ClipInstance& instance, Action* step) {
	deluge::modulation::LaneOperation operation; // one structural change: published once both are gone
	Clip* clip = instance.clip;
	RemoveInstance edit{project::TrackId{output.id().value_or(0)}, ensure_instance_id(ctx.model.topology, instance)};
	if (const Error error = apply(ctx, edit, step); error != Error::NONE) {
		return error; // the instance stays, so its clip does too
	}
	ctx.song.deletingClipInstanceForClip(&output, clip, step, true);
	return Error::NONE;
}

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

/// @return @p clip's id, or nullopt for none.
[[nodiscard]] std::optional<project::ClipId> id_of(const Clip* clip) {
	return clip != nullptr ? std::optional{project::ClipId{clip->id()}} : std::nullopt;
}

/// @return Whether @p pos keeps the instance at @p index in order among its neighbours in @p output.
[[nodiscard]] bool keeps_order(const Output& output, int32_t index, int32_t pos) {
	const bool after_previous = index == 0 || output.clipInstances[index - 1].pos < pos;
	const bool before_next = index + 1 >= std::ssize(output.clipInstances) || pos < output.clipInstances[index + 1].pos;
	return after_previous && before_next;
}

// The instance store: each track's record (project::Track::instances) is the store, and the output's list mirrors it
// at the same index for the readers not yet on the table. Every Edit and model write changes both through these.

/// @return @p output's track record, made when the records have none for it yet (an output added since the last
///         refresh); nullptr for an output with no id (the records hold none).
[[nodiscard]] project::Track* record_of(Context& ctx, const Output& output) {
	const std::optional<uint32_t> id = output.id();
	if (!id) {
		return nullptr;
	}
	for (project::Track& track : ctx.model.topology.tracks) {
		if (std::to_underlying(track.id) == *id) {
			return &track;
		}
	}
	return &ctx.model.topology.tracks.emplace_back(project::Track{.id = project::TrackId{*id}});
}

/// @return @p clip's id in the records: 0 for none.
[[nodiscard]] project::ClipId record_clip(const Clip* clip) {
	return project::ClipId{clip != nullptr ? clip->id() : 0};
}

/// @brief Inserts an instance in position order into @p output's record and its list.
/// @return Its index, or nullopt with nothing changed when there was no room.
[[nodiscard]] std::optional<int32_t> store_insert(Context& ctx, Output& output, Clip* clip, int32_t pos, int32_t length,
                                                  project::InstanceId id) {
	project::Track* record = record_of(ctx, output);
	if (!output.clipInstances.reserveExtra(1)) {
		return std::nullopt;
	}
	const std::expected<int32_t, project::AllocError> at = output.clipInstances.insertSorted(pos);
	if (!at) {
		return std::nullopt; // not reached: the room was reserved above
	}
	AudioExcludedSection section; // the render walks the arrangement's instances: it sees this one whole
	ClipInstance& instance = output.clipInstances[*at];
	instance.clip = clip;
	instance.length = length;
	instance.id = id;
	if (record != nullptr) {
		record->instances.insert(record->instances.begin() + *at,
		                         project::Instance{.id = id, .clip = record_clip(clip), .pos = pos, .length = length});
	}
	bridge::mark_topology_dirty();
	return *at;
}

/// @brief Erases the instance at @p index of @p output from its record and its list.
void store_erase(Context& ctx, Output& output, int32_t index) {
	project::Track* record = record_of(ctx, output);
	AudioExcludedSection section;
	output.clipInstances.erase(output.clipInstances.begin() + index);
	if (record != nullptr && index < std::ssize(record->instances)) {
		record->instances.erase(record->instances.begin() + index);
	}
	bridge::mark_topology_dirty();
}

/// @brief Sets the instance at @p index of @p output: its position, length and clip, each when given.
void store_set(Context& ctx, Output& output, int32_t index, std::optional<int32_t> pos, std::optional<int32_t> length,
               std::optional<Clip*> clip) {
	project::Track* record = record_of(ctx, output);
	AudioExcludedSection section;
	ClipInstance& instance = output.clipInstances[index];
	project::Instance* held =
	    record != nullptr && index < std::ssize(record->instances) ? &record->instances[index] : nullptr;
	if (pos) {
		instance.pos = *pos;
		if (held != nullptr) {
			held->pos = *pos;
		}
	}
	if (length) {
		instance.length = *length;
		if (held != nullptr) {
			held->length = *length;
		}
	}
	if (clip) {
		instance.clip = *clip;
		if (held != nullptr) {
			held->clip = record_clip(*clip);
		}
	}
	bridge::mark_topology_dirty();
}

/// @brief Empties @p output's record and its list.
void store_clear(Context& ctx, Output& output) {
	project::Track* record = record_of(ctx, output);
	AudioExcludedSection section;
	output.clipInstances.clear();
	if (record != nullptr) {
		record->instances.clear();
	}
	bridge::mark_topology_dirty();
}

} // namespace

namespace writes {

std::optional<project::InstanceId> insert(Context& ctx, Output& output, Clip* clip, int32_t pos, int32_t length) {
	model::InstanceOperation operation{ctx.song};
	const project::InstanceId id = ctx.model.topology.mint_instance();
	if (!store_insert(ctx, output, clip, pos, length, id)) {
		return std::nullopt;
	}
	return id;
}

void erase(Context& ctx, Output& output, project::InstanceId id) {
	model::InstanceOperation operation{ctx.song};
	if (const std::optional<int32_t> at = instance_index(output, id)) {
		store_erase(ctx, output, *at);
	}
}

void set(Context& ctx, Output& output, project::InstanceId id, int32_t length, std::optional<Clip*> clip) {
	model::InstanceOperation operation{ctx.song};
	if (const std::optional<int32_t> at = instance_index(output, id)) {
		store_set(ctx, output, *at, std::nullopt, length, clip);
	}
}

void erase_instances_of(Context& ctx, Output& output, const Clip& clip) {
	model::InstanceOperation operation{ctx.song};
	for (int32_t i = 0; i < std::ssize(output.clipInstances);) {
		if (output.clipInstances[i].clip == &clip) {
			store_erase(ctx, output, i);
		}
		else {
			i++;
		}
	}
}

void clear(Context& ctx, Output& output) {
	model::InstanceOperation operation{ctx.song};
	store_clear(ctx, output);
}

void swap(Context& ctx, Output& a, Output& b) {
	model::InstanceOperation operation{ctx.song};
	project::Track* record_a = record_of(ctx, a);
	project::Track* record_b = record_of(ctx, b);
	AudioExcludedSection section;
	a.clipInstances.swap(b.clipInstances);
	if (record_a != nullptr && record_b != nullptr) {
		std::swap(record_a->instances, record_b->instances);
	}
	bridge::mark_topology_dirty();
}

bool reserve(Output& output, std::size_t count) {
	return output.clipInstances.reserveExtra(count).has_value();
}

} // namespace writes

std::expected<Inverse, Error> AddInstance::apply(Context& ctx) {
	model::InstanceOperation operation{ctx.song}; // the table republished before the render resumes
	Output* output = output_of(ctx, track_);
	const std::optional<Clip*> clip = clip_of(ctx, fields_.clip);
	if (output == nullptr || !clip) {
		return std::unexpected(Error::BUG);
	}
	const project::InstanceId id = id_ ? *id_ : ctx.model.topology.mint_instance();
	Inverse inverse = make_inverse<RemoveInstance>(track_, id);
	if (!store_insert(ctx, *output, *clip, fields_.pos, fields_.length, id)) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	id_ = id;
	return inverse;
}

std::expected<Inverse, Error> RemoveInstance::apply(Context& ctx) {
	model::InstanceOperation operation{ctx.song}; // the table republished before the render resumes
	Output* output = output_of(ctx, track_);
	const std::optional<int32_t> index = output != nullptr ? instance_index(*output, id_) : std::nullopt;
	if (!index) {
		return std::unexpected(Error::BUG);
	}
	const ClipInstance& instance = output->clipInstances[*index];
	Inverse inverse = make_inverse<AddInstance>(
	    track_, InstanceFields{.clip = id_of(instance.clip), .pos = instance.pos, .length = instance.length}, id_);
	store_erase(ctx, *output, *index);
	return inverse;
}

std::expected<Inverse, Error> MoveInstance::apply(Context& ctx) {
	model::InstanceOperation operation{ctx.song}; // the table republished before the render resumes
	Output* from = output_of(ctx, from_);
	Output* to = output_of(ctx, to_);
	const std::optional<int32_t> index = from != nullptr ? instance_index(*from, id_) : std::nullopt;
	if (to == nullptr || !index) {
		return std::unexpected(Error::BUG);
	}
	const ClipInstance moved = from->clipInstances[*index];
	Inverse inverse = make_inverse<MoveInstance>(to_, id_, from_, moved.pos);
	if (from == to && keeps_order(*from, *index, pos_)) {
		store_set(ctx, *from, *index, pos_, std::nullopt, std::nullopt);
		return inverse;
	}
	// Out of its place and into the new one: the room first, so the insert cannot fail once the erase is done
	if (!to->clipInstances.reserveExtra(1)) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	AudioExcludedSection section; // the render sees it gone from one place and in the other at once
	store_erase(ctx, *from, *index);
	if (!store_insert(ctx, *to, moved.clip, pos_, moved.length, id_)) {
		return std::unexpected(Error::INSUFFICIENT_RAM); // not reached: the room was reserved above
	}
	return inverse;
}

std::expected<Inverse, Error> ResizeInstance::apply(Context& ctx) {
	model::InstanceOperation operation{ctx.song}; // the table republished before the render resumes
	Output* output = output_of(ctx, track_);
	const std::optional<int32_t> index = output != nullptr ? instance_index(*output, id_) : std::nullopt;
	if (!index) {
		return std::unexpected(Error::BUG);
	}
	Inverse inverse = make_inverse<ResizeInstance>(track_, id_, output->clipInstances[*index].length);
	store_set(ctx, *output, *index, std::nullopt, length_, std::nullopt);
	return inverse;
}

std::expected<Inverse, Error> SetInstanceClip::apply(Context& ctx) {
	model::InstanceOperation operation{ctx.song}; // the table republished before the render resumes
	Output* output = output_of(ctx, track_);
	const std::optional<int32_t> index = output != nullptr ? instance_index(*output, id_) : std::nullopt;
	const std::optional<Clip*> clip = clip_of(ctx, clip_);
	if (!index || !clip) {
		return std::unexpected(Error::BUG);
	}
	const ClipInstance& instance = output->clipInstances[*index];
	Inverse inverse = make_inverse<SetInstanceClip>(track_, id_, id_of(instance.clip), instance.length);
	store_set(ctx, *output, *index, std::nullopt, length_, *clip);
	return inverse;
}

std::expected<Inverse, Error> ShiftInstances::apply(Context& ctx) {
	model::InstanceOperation operation{ctx.song}; // the table republished before the render resumes
	Output* output = output_of(ctx, track_);
	if (output == nullptr) {
		return std::unexpected(Error::BUG);
	}
	project::model_vector<int32_t> indices;
	if (ids_) {
		for (const project::InstanceId id : *ids_) {
			const std::optional<int32_t> index = instance_index(*output, id);
			if (!index) {
				return std::unexpected(Error::BUG);
			}
			indices.push_back(*index);
		}
	}
	else {
		for (int32_t i = output->clipInstances.firstAtOrAfter(from_); i < std::ssize(output->clipInstances); ++i) {
			indices.push_back(i);
		}
	}
	project::model_vector<project::InstanceId> moved;
	moved.reserve(indices.size());
	for (const int32_t index : indices) {
		moved.push_back(ensure_instance_id(ctx.model.topology, output->clipInstances[index]));
	}
	Inverse inverse = make_inverse<ShiftInstances>(track_, std::move(moved), -amount_);
	AudioExcludedSection section; // the render walks the arrangement's instances: the whole run moves at once
	for (const int32_t index : indices) {
		store_set(ctx, *output, index, output->clipInstances[index].pos + amount_, std::nullopt, std::nullopt);
	}
	return inverse;
}

} // namespace deluge::edits
