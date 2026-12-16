#include "project/param_notices.h"

#include <utility>

namespace deluge::project {

namespace {

/// The latest followed write not yet taken.
std::optional<FollowedWrite>& pending() {
	static std::optional<FollowedWrite> write;
	return write;
}

} // namespace

void post_followed_write(const FollowedWrite& write) {
	pending() = write;
}

std::optional<FollowedWrite> take_followed_write() {
	return std::exchange(pending(), std::nullopt);
}

} // namespace deluge::project
