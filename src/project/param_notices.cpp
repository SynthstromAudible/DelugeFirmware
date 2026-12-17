#include "project/param_notices.h"

#include "project/edit_keep_alive.h"
#include "project/owner_key.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <utility>

namespace deluge::project {

namespace {

/// The latest followed write not yet taken.
std::optional<FollowedWrite>& pending() {
	static std::optional<FollowedWrite> write;
	return write;
}

/// The played automation's bits not yet taken: the render ORs bits in and the UI exchanges them for 0, so neither loses
/// the other's.
std::atomic<uint8_t>& posted_automation() {
	static constinit std::atomic<uint8_t> bits{0};
	return bits;
}

} // namespace

void post_followed_write(const FollowedWrite& write) {
	pending() = write;
}

std::optional<FollowedWrite> take_followed_write() {
	return std::exchange(pending(), std::nullopt);
}

bool post_param_automation(const OwnerKey& owner, const std::optional<OwnerKey>& sound_menu_owner,
                           bool update_mod_levels) {
	const uint8_t mod_levels = update_mod_levels ? kParamNoticeModLevels : 0;
	if (edit_keep_alive().owner() == owner) {
		posted_automation().fetch_or(kParamNoticeKnobs | mod_levels, std::memory_order_relaxed);
		return true;
	}
	if (sound_menu_owner == owner) {
		posted_automation().fetch_or(kParamNoticeSoundMenu | mod_levels, std::memory_order_relaxed);
		return true;
	}
	return false;
}

uint8_t take_param_automation() {
	return posted_automation().exchange(0, std::memory_order_relaxed);
}

} // namespace deluge::project
