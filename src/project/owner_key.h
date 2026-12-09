#pragma once

#include "project/param_address.h"

#include <compare>
#include <cstdint>
#include <optional>

namespace deluge::project {

/// @brief An owner of params as an address names it, without the param: the owner, and for an INSTRUMENT or DRUM owner
///        the clip whose override it is (none: the owner's shared default). Every lane of one owner shares its key.
struct OwnerKey {
	OwnerId owner{};
	std::optional<uint32_t> clip_id;

	/// @brief The key of the owner @p address names.
	[[nodiscard]] static constexpr OwnerKey of(const ParamAddress& address) {
		return {.owner = address.owner, .clip_id = address.clip_id};
	}

	auto operator<=>(const OwnerKey&) const = default;
};

} // namespace deluge::project
