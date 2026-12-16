#pragma once
/// @file
/// @brief The keyboard's sidebar columns: eight functions, any two of which the sidebar's two columns show, each
///        keeping its state in the clip's `project::KeyboardColumnsState`.
///
/// A column is told of its pads as legacy's `ControlColumn::handlePad` was: once on the press (`active`), once on the
/// release, the release knowing whether the pad was held long enough to count as a momentary use (`held`).

#include "music/scales.h"
#include "project/keyboard_state.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/keyboard_columns.h"
#include "ui/scenes/bind/ports/session_macros.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::ui::scenes::services {
class GlobalControls;
}

namespace deluge::ui::scenes::keyboard {

/// @brief What a column reads and acts on: bound by the sidebar for each call.
struct ColumnContext {
	project::KeyboardColumnsState& state;
	Layout& layout;
	bind::KeyboardColumns* port = nullptr;
	bind::ClipEdits* edits = nullptr;
	bind::SessionMacros* macros = nullptr;
	services::GlobalControls* global = nullptr;
	std::span<const PressedPad> presses;
	std::optional<music::ScaleChoice> scale; ///< the song's scale now, if known
	bool shift = false;
	bool affect_entire = false;
	bool velocity_glide = false; ///< a held velocity pad's value stays on its release
	bool modwheel_glide = false; ///< a held mod pad's value stays on its release
	uint32_t now_ms = 0;
};

/// @brief One column function.
class Column {
public:
	virtual ~Column() = default;
	/// @brief Draw the column into @p image's column @p x.
	virtual void render(PadImage& image, int32_t x, ColumnContext& c) = 0;
	/// @brief A pad of the column pressed or released.
	virtual void pad(const PressedPad& pad, ColumnContext& c) = 0;
	/// @brief A vertical turn while pad @p y is held. @return Whether the column took it.
	virtual bool vertical(int32_t y, int32_t offset, ColumnContext& c) {
		(void)y, (void)offset, (void)c;
		return false;
	}
	/// @brief The column's function is being swapped out of its side: put back what a momentary use changed.
	virtual void leave(ColumnContext& c) { (void)c; }
};

/// @brief Velocity: the bottom pad plays at the column's minimum, the top at its maximum.
class VelocityColumn final : public Column {
public:
	void render(PadImage& image, int32_t x, ColumnContext& c) override;
	void pad(const PressedPad& pad, ColumnContext& c) override;
	bool vertical(int32_t y, int32_t offset, ColumnContext& c) override;
	void leave(ColumnContext& c) override;
};

/// @brief The mod wheel, sent to the instrument as MIDI input's would be.
class ModColumn final : public Column {
public:
	void render(PadImage& image, int32_t x, ColumnContext& c) override;
	void pad(const PressedPad& pad, ColumnContext& c) override;
	bool vertical(int32_t y, int32_t offset, ColumnContext& c) override;
	void leave(ColumnContext& c) override;
};

/// @brief A chord every played note carries: held for a moment, or latched by a tap.
class ChordColumn final : public Column {
public:
	void render(PadImage& image, int32_t x, ColumnContext& c) override;
	void pad(const PressedPad& pad, ColumnContext& c) override;
	void leave(ColumnContext& c) override;
};

/// @brief The clip's chord memory: a slot plays its notes, a release stores the held ones into an empty slot (SHIFT:
///        into any, or clears it).
class ChordMemColumn final : public Column {
public:
	void render(PadImage& image, int32_t x, ColumnContext& c) override;
	void pad(const PressedPad& pad, ColumnContext& c) override;
};

/// @brief The song's chord memory, as the clip's.
class SongChordMemColumn final : public Column {
public:
	void render(PadImage& image, int32_t x, ColumnContext& c) override;
	void pad(const PressedPad& pad, ColumnContext& c) override;
};

/// @brief Eight scales: a tap sets one, a hold tries it until the release; a vertical turn picks a pad's scale.
class ScaleModeColumn final : public Column {
public:
	void render(PadImage& image, int32_t x, ColumnContext& c) override;
	void pad(const PressedPad& pad, ColumnContext& c) override;
	bool vertical(int32_t y, int32_t offset, ColumnContext& c) override;
	void leave(ColumnContext& c) override;

private:
	/// @brief Set @p scale through the clip's edits; true when it changed.
	static bool set_scale(music::ScaleChoice scale, ColumnContext& c);
	/// @brief Put the previous scale back, and the pad that shows it.
	static void restore(ColumnContext& c);
};

/// @brief A DX7 synth's six operators: a tap switches one off or on, SHIFT + tap opens its page.
class DxColumn final : public Column {
public:
	void render(PadImage& image, int32_t x, ColumnContext& c) override;
	void pad(const PressedPad& pad, ColumnContext& c) override;
};

/// @brief The song's session macros: a release runs one, a vertical turn steps its kind.
class SessionColumn final : public Column {
public:
	void render(PadImage& image, int32_t x, ColumnContext& c) override;
	void pad(const PressedPad& pad, ColumnContext& c) override;
	bool vertical(int32_t y, int32_t offset, ColumnContext& c) override;
};

} // namespace deluge::ui::scenes::keyboard
