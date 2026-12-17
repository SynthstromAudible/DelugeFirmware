#include "project/edit_keep_alive.h"
#include "project/owner_key.h"
#include <cstdint>
#include <optional>

namespace deluge::project {

namespace {

/// @brief Whether @p key's owner lives on the clip @p clip_id: the clip, one of its rows, or an override for it.
bool lives_on_clip(const OwnerKey& key, uint32_t clip_id) {
	if (key.clip_id == clip_id) {
		return true;
	}
	return (key.owner.kind == OwnerId::Kind::CLIP || key.owner.kind == OwnerId::Kind::NOTE_ROW)
	       && key.owner.id == clip_id;
}

} // namespace

void EditKeepAlive::publish(const std::optional<OwnerKey>& owner, std::optional<uint32_t> clip_id,
                            std::optional<uint32_t> drum_id, const Song* song) {
	owner_.store(owner);
	clip_id_ = clip_id;
	drum_id_ = drum_id;
	song_ = song;
}

bool EditKeepAlive::forget_clip(uint32_t clip_id) {
	bool forgot = false;
	if (const std::optional<OwnerKey> owner = owner_.load(); owner.has_value() && lives_on_clip(*owner, clip_id)) {
		owner_.store(std::nullopt);
		drum_id_.reset();
		forgot = true;
	}
	if (clip_id_ == clip_id) {
		clip_id_.reset();
		forgot = true;
	}
	return forgot;
}

void EditKeepAlive::forget_all() {
	owner_.store(std::nullopt);
	clip_id_.reset();
	drum_id_.reset();
	focus_request_.reset();
	song_ = nullptr;
}

bool EditKeepAlive::forget_song(const Song& song) {
	if (song_ != nullptr && song_ != &song) {
		return false;
	}
	forget_all();
	return true;
}

EditKeepAlive& edit_keep_alive() {
	static EditKeepAlive set;
	return set;
}

} // namespace deluge::project
