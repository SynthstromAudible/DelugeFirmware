#pragma once
/// @file
/// @brief A keyboard layout: how the main pads map to notes, and how they are drawn. The scene holds one of each and
///        asks the current one; each reads the clip it plays through the `LayoutContext` the scene binds before
///        every call.

#include "gui/l10n/strings.h"
#include "music/pitch_class_set.h"
#include "music/scales.h"
#include "project/keyboard_state.h"
#include "project/track_kind.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_notes.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/keyboard/notes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace deluge::ui::scenes::keyboard {

/// @brief The grid's main pads, and the two sidebar columns beside them.
inline constexpr int32_t kWidth = 16;
inline constexpr int32_t kHeight = 8;
inline constexpr int32_t kSidebarWidth = 2;

/// @brief A layout's pads, row by row (y 0 at the bottom), the sidebar's two columns last.
using PadImage = std::array<std::array<RGB, kWidth + kSidebarWidth>, kHeight>;

/// @brief Whether a layout needs the clip in or out of scale mode.
enum class RequiredScaleMode : uint8_t { Undefined, Disabled, Enabled };

/// @brief What a layout reads and writes of the clip: bound by the scene before each call.
struct LayoutContext {
	bind::KeyboardClip clip;
	project::KeyboardState* state = nullptr; ///< the scene's copy of the clip's keyboard state
	const bind::KeyboardFacts* facts = nullptr;
	bind::KeyboardSettings settings;
	bind::ClipNotes* notes = nullptr; ///< for velocity drums' drum selection
	bind::ClipEdits* edits = nullptr; ///< for the chord keyboard's scale
	uint32_t now_ms = 0;              ///< the shell's clock
	uint32_t hold_ms = 0;             ///< a press shorter than this is short
};

/// @brief The sidebar columns as a layout reaches them: a layout hands them the pads and the encoders first, as
///        legacy's `ColumnControlsKeyboard` base did.
class ColumnHooks {
public:
	virtual ~ColumnHooks() = default;
	/// @brief The sidebar pads among @p presses, after the layout has evaluated the main pads (a chord column reads
	///        the notes it played).
	virtual void evaluate(std::span<const PressedPad> presses, class Layout& layout) = 0;
	/// @brief A turn a held column pad takes.
	virtual bool vertical(int32_t offset) = 0;
	virtual bool horizontal(int32_t offset, bool shift) = 0;
	/// @brief The two columns' pads.
	virtual void render(PadImage& image, class Layout& layout) = 0;
};

class Layout {
public:
	virtual ~Layout() = default;
	void bind(LayoutContext& ctx) { ctx_ = &ctx; }

	/// @brief Turn the held pads into notes (`notes()`), from scratch.
	virtual void evaluate(std::span<const PressedPad> presses) = 0;
	virtual void vertical(int32_t offset) = 0;
	/// @brief A horizontal turn; with offset 0 it only puts the scroll back in range.
	virtual void horizontal(int32_t offset, bool shift, std::span<const PressedPad> presses, bool encoder_pressed) = 0;
	/// @brief Recompute what the layout caches of the clip (its colours), after a scroll or a clip change.
	virtual void precalculate() = 0;
	virtual void render(PadImage& image) { (void)image; }

	[[nodiscard]] virtual l10n::String name() const = 0;
	[[nodiscard]] virtual bool supports_instrument() const { return false; }
	[[nodiscard]] virtual bool supports_kit() const { return false; }
	[[nodiscard]] virtual RequiredScaleMode required_scale_mode() const { return RequiredScaleMode::Undefined; }
	[[nodiscard]] virtual bool supports_scale(music::ScaleChoice scale) const {
		(void)scale;
		return true;
	}
	/// @brief Whether the layout lets a sidebar column take @p column's function.
	[[nodiscard]] virtual bool allows_column(project::KeyboardColumn column) const {
		(void)column;
		return true;
	}

	/// @brief Whether the layout has sidebar columns (all but norns).
	[[nodiscard]] virtual bool has_columns() const { return true; }
	/// @brief The sidebar's pads: the columns', or dark for a layout without.
	void render_sidebar(PadImage& image) {
		if (has_columns() && columns != nullptr) {
			columns->render(image, *this);
			return;
		}
		for (auto& row : image) {
			row[kWidth] = RGB{};
			row[kWidth + 1] = RGB{};
		}
	}

	/// @brief A popup of @p text (legacy's `displayPopup`).
	static void popup(std::string_view text);

	[[nodiscard]] NotesState& notes() { return notes_; }
	ColumnHooks* columns = nullptr;
	/// @brief The velocity the layout plays at: the velocity column's.
	uint8_t velocity = 64;

protected:
	[[nodiscard]] project::KeyboardState& state() const { return *ctx_->state; }
	[[nodiscard]] bool is_kit() const { return ctx_->clip.kind == project::TrackKind::KIT; }
	/// @brief The song's root, in one octave.
	[[nodiscard]] int16_t root_note() const { return ctx_->clip.root_note; }
	[[nodiscard]] bool scale_mode() const { return ctx_->clip.in_scale_mode; }
	[[nodiscard]] uint8_t scale_note_count() const { return static_cast<uint8_t>(ctx_->clip.scale_notes.count()); }
	[[nodiscard]] music::PitchClassSet scale_notes() const { return ctx_->clip.scale_notes; }
	[[nodiscard]] uint8_t default_velocity() const { return ctx_->clip.default_velocity; }
	[[nodiscard]] static int32_t lowest_clip_note() { return 0; }
	/// @brief A kit's last row, otherwise the keyboard's top note.
	[[nodiscard]] int32_t highest_clip_note() const {
		return is_kit() ? ctx_->clip.kit_rows - 1 : kHighestKeyboardNote;
	}
	[[nodiscard]] RGB note_colour(int32_t note) const {
		const bind::PadColour c =
		    ctx_->facts != nullptr ? ctx_->facts->note_colour(ctx_->clip.clip, note) : bind::PadColour{};
		return RGB{c.r, c.g, c.b};
	}
	[[nodiscard]] uint8_t highlighted(int32_t note) const {
		return ctx_->facts != nullptr && note >= 0 && note < kHighestKeyboardNote
		           ? ctx_->facts->highlighted_notes()[note]
		           : 0;
	}
	[[nodiscard]] uint8_t norns(int32_t note) const {
		return ctx_->facts != nullptr && note >= 0 && note < kHighestKeyboardNote ? ctx_->facts->norns_notes()[note]
		                                                                          : 0;
	}
	[[nodiscard]] bool highlights_incoming() const { return ctx_->settings.highlight_incoming_notes; }

	[[nodiscard]] bool in_open_range(int32_t note) const {
		return ctx_->facts != nullptr && ctx_->facts->note_in_open_range(note);
	}
	void evaluate_columns(std::span<const PressedPad> presses) {
		if (columns != nullptr) {
			columns->evaluate(presses, *this);
		}
	}
	[[nodiscard]] bool columns_take_vertical(int32_t offset) { return columns != nullptr && columns->vertical(offset); }
	[[nodiscard]] bool columns_take_horizontal(int32_t offset, bool shift) {
		return columns != nullptr && columns->horizontal(offset, shift);
	}
	/// @brief Play @p note, and the chord column's notes above it.
	void enable_note(uint8_t note, uint8_t note_velocity) {
		notes_.enable(note, note_velocity);
		for (size_t i = 1; i < project::kChordColumnNotes; i++) {
			const uint8_t offset = state().columns.chord.semitone_offsets[i];
			if (offset == 0) {
				break;
			}
			notes_.enable(note + offset, note_velocity, true);
		}
	}

	NotesState notes_{};
	LayoutContext* ctx_ = nullptr;
};

} // namespace deluge::ui::scenes::keyboard
