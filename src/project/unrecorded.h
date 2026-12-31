#pragma once

/// @file
/// @brief The argument a write no step holds passes where a store asks what notes it: a load's, a fresh record's, an
///        undo's restore, the render's. It notes the write nowhere; the write audit counts it as a store with nothing
///        to note it does (note_unheld_record_edit()).

namespace deluge::project {

/// @brief Notes nowhere. It stands for every store's notes-nothing value (a default-made `Noted`), so a write takes it
///        where it takes a transaction's sink, and no write is left without one by a missing argument.
struct Unrecorded {
	/// @return The notes-nothing value of a store's `Noted`.
	template <class Noted>
	requires requires(Noted noted) {
		noted.note;
		noted.context;
	}
	constexpr operator Noted() const noexcept { // NOLINT(*-explicit-constructor): a tag every store takes
		return Noted{};
	}
};

/// @brief The one Unrecorded: `write(key, kUnrecorded)`.
inline constexpr Unrecorded kUnrecorded{};

} // namespace deluge::project
