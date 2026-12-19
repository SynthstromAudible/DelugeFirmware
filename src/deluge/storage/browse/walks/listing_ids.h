#pragma once

/// @file
/// @brief The id a listing gives a song instrument it lists (`bind::ListingEntry::instrument`), and the instrument an
///        id names: the instrument's address, so neither side keeps a table.

#include <cstdint>

class Instrument;

namespace deluge::storage::browse {

/// @return The id a listing entry carries for @p instrument; 0 for none.
[[nodiscard]] inline uint64_t listing_id_of(const Instrument* instrument) {
	return reinterpret_cast<uintptr_t>(instrument);
}

/// @return The song instrument @p id names, the inverse of `listing_id_of`; null for 0.
[[nodiscard]] inline Instrument* instrument_of(uint64_t id) {
	return reinterpret_cast<Instrument*>(static_cast<uintptr_t>(id));
}

} // namespace deluge::storage::browse
