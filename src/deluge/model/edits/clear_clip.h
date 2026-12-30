#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"
#include "project/note_address.h"

import std.compat;

namespace deluge::edits {

/// @brief Clears a whole clip's contents (the CLIP_CLEAR gesture), for instrument and audio clips alike: its notes and
///        MPE, or an audio clip's sample, and its automation, as the flags say.
class ClearClip final : public ReversibleEdit {
public:
	/// @param address             The clip to clear.
	/// @param clearAutomation     Whether its param automation goes too.
	/// @param clearSequenceAndMPE Whether its notes and MPE (an audio clip: its sample) go too.
	ClearClip(project::ClipAddress address, bool clearAutomation, bool clearSequenceAndMPE)
	    : address_(address), clearAutomation_(clearAutomation), clearSequenceAndMPE_(clearSequenceAndMPE) {}

	/// @return No inverse: the step's row pairs and lane record hold an instrument clip's rows and lanes (an audio
	///         clip's sample records into the step); Error::BUG where the song holds no such clip.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its rows and lanes are held by the step's records, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipAddress address_;
	bool clearAutomation_;
	bool clearSequenceAndMPE_;
};

/// @brief Clears an instrument clip's notes in [start, end) on every row (an overwriting paste's area).
class ClearArea final : public ReversibleEdit {
public:
	/// @param address The clip.
	/// @param start   The area's start, in ticks.
	/// @param end     Its end.
	ClearArea(project::ClipAddress address, int32_t start, int32_t end) : address_(address), start_(start), end_(end) {}

	/// @return No inverse: the step's row pairs hold the rows; Error::BUG for a gone or audio clip.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its rows are held by the step's row pairs, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipAddress address_;
	int32_t start_;
	int32_t end_;
};

/// @brief Clears one row's notes in [start, start + length), a note reaching into it cut at its start (an overwriting
///        paste into the selected drum's row; a tail press shortening a held note, on every screen of a wrap-editing
///        clip).
class ClearRowArea final : public ReversibleEdit {
public:
	/// @param row          The row.
	/// @param start        The area's start, in ticks.
	/// @param length       Its length.
	/// @param every_screen Whether a wrap-editing clip clears the area on each of its screens.
	ClearRowArea(project::NoteRowAddress row, int32_t start, int32_t length, bool every_screen = false)
	    : row_(row), start_(start), length_(length), every_screen_(every_screen) {}

	/// @return No inverse: the step's row pairs hold the row; Error::BUG for a gone row.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its row is held by the step's row pairs, as pairs of what it was and is.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::NoteRowAddress row_;
	int32_t start_;
	int32_t length_;
	bool every_screen_;
};

} // namespace deluge::edits
