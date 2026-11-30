#pragma once

/// @file
/// @brief A window over the interaction tier's synchronous-call meter (`libdeluge/tier.h`): opened before a browser
///        visit, closed after it, and reported as the card calls the visit made on the interaction tier. A browser's
///        folder is listed through the directory channel, so a visit after boot makes none; a listing's walk of the
///        channel's in-memory snapshot (`dir_read`, `dir_close`) is not card I/O and is reported but not counted.

#include "libdeluge/tier.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace deluge::harness {

class TierWindow {
public:
	/// @brief Open the window: every synchronous call from here on is the visit's.
	void open() {
		open_ = true;
		before_.clear();
		for (uint8_t e = 0; e < deluge_tier_sync_entries(); ++e) {
			before_.push_back(deluge_tier_sync_count(e));
		}
	}
	/// @brief Close the window, adding the calls since `open` to the visits' sum; nothing when it is not open.
	void close() {
		if (!open_) {
			return;
		}
		open_ = false;
		during_.resize(deluge_tier_sync_entries(), 0);
		for (uint8_t e = 0; e < deluge_tier_sync_entries(); ++e) {
			during_[e] += deluge_tier_sync_count(e) - (e < before_.size() ? before_[e] : 0);
		}
	}
	/// @brief Print `<prefix>-TIER-AT entry= n= card=` for each entry with calls, and `<prefix>-TIER sync=<n>`.
	/// @return The card calls the visits made on the interaction tier.
	uint32_t report(const char* prefix) const {
		uint32_t total = 0;
		for (uint8_t e = 0; e < deluge_tier_sync_entries(); ++e) {
			const uint32_t n = e < during_.size() ? during_[e] : 0;
			const bool card = touches_card(deluge_tier_sync_name(e));
			if (n != 0) {
				std::printf("%s-TIER-AT entry=%s n=%u card=%d\n", prefix, deluge_tier_sync_name(e), n, card ? 1 : 0);
			}
			if (card) {
				total += n;
			}
		}
		std::printf("%s-TIER sync=%u\n", prefix, total);
		return total;
	}

private:
	/// @return Whether meter entry @p name reaches the card: a walk, or drop, of a channel snapshot does not.
	static bool touches_card(const char* name) {
		return std::strcmp(name, "dir_read") != 0 && std::strcmp(name, "dir_close") != 0;
	}

	bool open_ = false;
	std::vector<uint32_t> before_;
	std::vector<uint32_t> during_;
};

} // namespace deluge::harness
