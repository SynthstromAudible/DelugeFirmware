#pragma once

/// @file
/// @brief What the keyboard's sidebar columns act on beyond the clip's keyboard state: the instrument's mod wheel, a
/// DX7
///        patch's operators, which scales the song offers, the song's chord memory, the session macros' kinds, and the
///        menu the sidebar's top-left pad can close.

#include "music/scales.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::scenes::bind {

/// @brief A DX7 operator as the DX column shows it.
enum class DxOperator : uint8_t {
	Off,       ///< switched off
	Carrier,   ///< sounding: it reaches an output bus
	Modulator, ///< modulating another
};

/// @brief The DX column's view of the clip's synth.
struct DxColumnFacts {
	bool dx = false;                       ///< the synth is a DX7 (the column draws nothing otherwise)
	std::array<DxOperator, 6> operators{}; ///< by operator, 0 to 5
	std::optional<int32_t> flash_row;      ///< the row the DX7 page open over the view flashes, if one
	bool operator==(const DxColumnFacts&) const = default;
};

/// @brief How many notes a song chord memory slot keeps, and its slots.
inline constexpr size_t kSongChordNotes = 10;
inline constexpr size_t kSongChordSlots = 8;

/// @brief The song's chord memory slot.
struct SongChord {
	std::array<uint8_t, kSongChordNotes> notes{};
	uint8_t count = 0;
	bool operator==(const SongChord&) const = default;
};

/// @brief The keyboard columns' actions. The app runs them as the legacy columns did; a spec records them.
class KeyboardColumns {
public:
	virtual ~KeyboardColumns() = default;
	/// @brief Send the mod wheel (MIDI CC 1, the Y axis) to the clip's instrument at @p value (0-127 in the top byte),
	///        as incoming MIDI would.
	virtual void mod_wheel(uint32_t value) = 0;

	[[nodiscard]] virtual DxColumnFacts dx() const = 0;
	/// @brief Switch DX operator @p op off or on: an edit of the patch.
	virtual void toggle_dx_operator(int32_t op) = 0;
	/// @brief Open the DX7 page on operator @p op (row @p op of the column; 6 and 7 are the global pages).
	virtual bool open_dx_page(int32_t op) = 0;

	/// @brief Whether the song offers @p scale: the user scale only when it has one, a preset unless it is disabled.
	[[nodiscard]] virtual bool scale_offered(music::ScaleChoice scale) const = 0;

	[[nodiscard]] virtual SongChord song_chord(size_t slot) const = 0;
	virtual void set_song_chord(size_t slot, const SongChord& chord) = 0;

	/// @brief Step macro slot @p y's kind by @p offset, aimed at the clip on screen (its clip, its track or its
	///        section).
	virtual void cycle_macro(uint8_t y, int32_t offset) = 0;

	/// @brief The sidebar's top-left pad with the community feature on: close the menu open over the view.
	/// @return Whether one closed.
	virtual bool exit_overlay() = 0;
};

} // namespace deluge::ui::scenes::bind
