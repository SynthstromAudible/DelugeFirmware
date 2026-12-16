#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/containers.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>

class Clip;
class Song;
class Output;

namespace deluge::project {
class Topology;
}

/// Edits of a track's arrangement instances, each naming its instance by id and keeping that id. Each returns its
/// inverse, made from the data it replaced, so undo and redo restore an instance under the id it had.
namespace deluge::edits {

/// @brief Whether @p output's track record holds the instance @p id: what `remove_instance_and_its_clip` needs to
///        succeed, asked before anything is recorded for it.
[[nodiscard]] bool holds_instance(const project::Topology& topology, const Output& output, project::InstanceId id);

/// @brief [interaction] Removes the instance @p id from @p output's arrangement, then its clip if that is an
///        arrangement-only clip (which no other instance plays): in that order, so an undo, walking back, has the clip
///        again before it re-adds the instance. One operation: the render's topology is published once, after both.
/// @param step The undo step to record into, or null for none.
/// @return The removal's error, with nothing changed (its clip kept too; Error::BUG for an id it does not hold); or
///         Error::NONE.
[[nodiscard]] Error remove_instance_and_its_clip(Context& ctx, Output& output, project::InstanceId id, Action* step);

/// @brief [interaction] Writes to a track's arrangement instances that record no undo: a load, a cascade (a clip's
///        deletion or a clip length followed), or a gesture whose history is wiped where today's is. Each runs in an
///        RecordOperation, so the track table is republished before the render resumes.
namespace writes {

/// @brief Inserts an instance in position order, under a newly minted id.
/// @param clip   The clip it plays, or nullptr for none.
/// @param pos    Where it starts, in ticks: no other instance of @p output starts there.
/// @param length How long it plays, in ticks.
/// @return Its id, or nullopt when there was no room.
[[nodiscard]] std::optional<project::InstanceId> insert(Context& ctx, Output& output, Clip* clip, int32_t pos,
                                                        int32_t length);

/// @brief Erases the instance @p id of @p output (nothing when it has none).
void erase(Context& ctx, Output& output, project::InstanceId id);

/// @brief Sets the instance @p id's length, and its clip when @p clip is given.
void set(Context& ctx, Output& output, project::InstanceId id, int32_t length, std::optional<Clip*> clip = {});

/// @brief Erases every instance of @p output that plays @p clip.
void erase_instances_of(Context& ctx, Output& output, const Clip& clip);

/// @brief Erases every instance of @p output.
void clear(Context& ctx, Output& output);

/// @brief Swaps two outputs' instances, ids kept (an instrument replaced by another), and the instances a load staged
///        on them. Both outputs must have ids: the records hold no track for one without.
void swap(Context& ctx, Output& a, Output& b);

} // namespace writes

/// @brief What an instance is made of: its clip, where it starts and how long it plays.
struct InstanceFields {
	std::optional<project::ClipId> clip; ///< The clip it plays; nullopt for an instance with none.
	int32_t pos{0};                      ///< Where it starts, in ticks.
	int32_t length{0};                   ///< How long it plays, in ticks.
};

/// @return A version of @p track without the instances @p ids names: what it held before a take added them.
/// @throws deluge::exception when there is no room for the version.
[[nodiscard]] project::Shared<project::Track> without_instances(const project::Track& track,
                                                                std::span<const project::InstanceId> ids);

/// @brief Adds an instance to a track's arrangement, in position order.
class AddInstance final : public ReversibleEdit {
public:
	/// @param track  The track whose arrangement it joins.
	/// @param fields What it is made of; the caller has checked that it fits.
	AddInstance(project::TrackId track, InstanceFields fields) : track_(track), fields_(fields) {}

	/// @return No inverse: its step holds its tracks' versions either side (versioned()).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return The id it was added under, once applied.
	[[nodiscard]] std::optional<project::InstanceId> added() const noexcept { return id_; }

private:
	project::TrackId track_;                ///< The track whose arrangement it joins.
	InstanceFields fields_;                 ///< What it is made of.
	std::optional<project::InstanceId> id_; ///< The id it was added under; set by apply.
};

/// @brief Removes an instance from a track's arrangement.
class RemoveInstance final : public ReversibleEdit {
public:
	/// @param track The track whose arrangement holds it.
	/// @param id    The instance.
	RemoveInstance(project::TrackId track, project::InstanceId id) : track_(track), id_(id) {}

	/// @return No inverse: its step holds its tracks' versions either side (versioned()).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId track_; ///< The track whose arrangement holds it.
	project::InstanceId id_; ///< The instance.
};

/// @brief Moves an instance to a new position, in its own track's arrangement or another's; its id stays.
class MoveInstance final : public ReversibleEdit {
public:
	/// @param from The track whose arrangement holds it.
	/// @param id   The instance.
	/// @param to   The track it moves to (@p from to stay in its row).
	/// @param pos  Where it starts after the move; the caller has checked that it fits.
	MoveInstance(project::TrackId from, project::InstanceId id, project::TrackId to, int32_t pos)
	    : from_(from), id_(id), to_(to), pos_(pos) {}

	/// @return No inverse: its step holds its tracks' versions either side (versioned()).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId from_;  ///< The track whose arrangement holds it.
	project::InstanceId id_; ///< The instance.
	project::TrackId to_;    ///< The track it moves to.
	int32_t pos_;            ///< Where it starts after the move, in ticks.
};

/// @brief Sets how long an instance plays.
class ResizeInstance final : public ReversibleEdit {
public:
	/// @param track  The track whose arrangement holds it.
	/// @param id     The instance.
	/// @param length The new length, in ticks; the caller has checked that it fits.
	ResizeInstance(project::TrackId track, project::InstanceId id, int32_t length)
	    : track_(track), id_(id), length_(length) {}

	/// @return No inverse: its step holds its tracks' versions either side (versioned()).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId track_; ///< The track whose arrangement holds it.
	project::InstanceId id_; ///< The instance.
	int32_t length_;         ///< The new length, in ticks.
};

/// @brief Points an instance at another clip (or none), with the length that goes with it.
class SetInstanceClip final : public ReversibleEdit {
public:
	/// @param track  The track whose arrangement holds it.
	/// @param id     The instance.
	/// @param clip   The clip it plays from now; nullopt for none.
	/// @param length Its length with that clip, in ticks.
	SetInstanceClip(project::TrackId track, project::InstanceId id, std::optional<project::ClipId> clip, int32_t length)
	    : track_(track), id_(id), clip_(clip), length_(length) {}

	/// @return No inverse: its step holds its tracks' versions either side (versioned()).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::TrackId track_;              ///< The track whose arrangement holds it.
	project::InstanceId id_;              ///< The instance.
	std::optional<project::ClipId> clip_; ///< The clip it plays from now; nullopt for none.
	int32_t length_;                      ///< Its length with that clip, in ticks.
};

/// @brief Moves a run of a track's instances by the same amount: inserting or deleting time.
///
/// The run is every instance at or after a position (the gesture's form), or the instances named. The run's order
/// holds; the caller has made room.
class ShiftInstances final : public ReversibleEdit {
public:
	/// @param track  The track whose arrangement holds them.
	/// @param from   The position the run starts at.
	/// @param amount How far they move, in ticks (negative: earlier).
	ShiftInstances(project::TrackId track, int32_t from, int32_t amount)
	    : track_(track), from_(from), amount_(amount) {}

	/// @param track  The track whose arrangement holds them.
	/// @param ids    The instances to move.
	/// @param amount How far they move, in ticks.
	ShiftInstances(project::TrackId track, project::model_vector<project::InstanceId> ids, int32_t amount)
	    : track_(track), ids_(std::move(ids)), amount_(amount) {}

	/// @return No inverse: its step holds its tracks' versions either side (versioned()).
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes and its ids' storage.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + (ids_ ? ids_->capacity() * sizeof(project::InstanceId) : 0);
	}

private:
	project::TrackId track_; ///< The track whose arrangement holds them.
	int32_t from_{0};        ///< The position the run starts at (the gesture's form).
	std::optional<project::model_vector<project::InstanceId>> ids_; ///< The instances named, when named.
	int32_t amount_;                                                ///< How far they move, in ticks.
};

} // namespace deluge::edits
