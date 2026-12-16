#pragma once

#include "project/owner_key.h"
#include "project/owner_key_cell.h"

#include <cstdint>
#include <optional>
#include <utility>

namespace deluge::project {

class Song;

/// @brief What the UI is editing, published for the model.
///
/// The knobs' owner, and the clip and drum they are on. The model reads it, never the UI: the reclaim of sounds that
/// will not sound spares what the knobs are on, and the render matches automation against the owner. The model writes
/// it only to forget what it is retiring, and to ask for the knobs to move to a clip; the UI takes the request on its
/// next fact drain.
class EditKeepAlive {
public:
	/// @brief [interaction] Publish what the knobs are on.
	/// @param owner The knobs' owner; none when they are on nothing.
	/// @param clip_id The clip they are on; none when they are on the song or on nothing.
	/// @param drum_id The drum they are on, if any.
	/// @param song The song's record they are on; null when the knobs are bound to none.
	void publish(const std::optional<OwnerKey>& owner, std::optional<uint32_t> clip_id, std::optional<uint32_t> drum_id,
	             const Song* song);

	/// @brief [interaction] Forget a clip that is going.
	///
	/// An owner on that clip (the clip itself, a row of it, or an instrument's or drum's override for it) goes, with
	/// the drum; a clip id that is that clip's goes.
	/// @param clip_id The going clip's id.
	/// @return Whether anything was forgotten.
	bool forget_clip(uint32_t clip_id);

	/// @brief [interaction] Forget everything: a song swap, teardown.
	void forget_all();
	/// @brief [interaction] Forget everything if the knobs are on @p song, a song going: a job that ran after the swap
	///        may already have put them on the incoming one. Knobs published on no song's record are forgotten too.
	/// @return Whether anything was forgotten.
	bool forget_song(const Song& song);

	/// @brief [any] The owner the render matches automation against.
	[[nodiscard]] std::optional<OwnerKey> owner() const { return owner_.load(); }

	/// @brief [interaction] Whether the reclaim must spare the clip @p clip_id.
	[[nodiscard]] bool keeps_clip(uint32_t clip_id) const { return clip_id_ == clip_id; }

	/// @brief [interaction] Whether the reclaim must spare the drum @p drum_id.
	[[nodiscard]] bool keeps_drum(uint32_t drum_id) const { return drum_id_ == drum_id; }

	/// @brief [interaction] Whether the knobs are on a clip, as opposed to the song or nothing.
	[[nodiscard]] bool on_clip() const { return clip_id_.has_value(); }

	/// @brief [interaction] Ask the UI to put the knobs on the clip @p clip_id at its next fact drain.
	void request_focus(uint32_t clip_id) { focus_request_ = clip_id; }

	/// @brief [interaction] The pending focus request, taken once.
	[[nodiscard]] std::optional<uint32_t> take_focus_request() { return std::exchange(focus_request_, std::nullopt); }

private:
	OwnerKeyCell owner_;
	std::optional<uint32_t> clip_id_;
	std::optional<uint32_t> drum_id_;
	std::optional<uint32_t> focus_request_;
	const Song* song_ = nullptr; ///< the song's record the knobs were published on; only compared, never read
};

/// @brief The one set the model and the UI share.
EditKeepAlive& edit_keep_alive();

} // namespace deluge::project
