#pragma once

#include "project/iterance.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "ui/scenes/services/drum_alert.h"
#include "ui/scenes/services/note_readout.h"

import std.compat;
import deluge.base.containers.fixed_vector;
import deluge.ui.shell.gesture;

namespace deluge::ui::scenes::services {

/// @brief How many edit pads can be held at once.
inline constexpr size_t kMaxEditPresses = 8;
/// @brief The grid rows a clip shows, which the audition state is kept over.
inline constexpr size_t kNoteRowsOnScreen = 8;
/// @brief How long an edit pad must be down to count as held rather than a tap or chord.
inline constexpr uint32_t kEditPadHoldMs = 80;
/// @brief A release this soon after the hold's last press, with nothing changed, deletes the held note: half a
///        second of 44.1 kHz samples at 44 a millisecond.
inline constexpr uint32_t kEditPadTapMs = 501;

/// @brief Which surface takes note edits now. A root surface (`CLIP_GRID`, `AUTOMATION_NOTES`, `AUTOMATION_PARAMS`) is
///        set by the clip view that is the root; a menu surface (`MENU_NOTE`, `MENU_NOTE_ROW`) lies over it while the
///        menu's note or note-row editor is open. `AUTOMATION_PARAMS` covers the automation overview too: the
///        automation view is the root and not in its note editor.
enum class NoteSurface : uint8_t { CLIP_GRID, AUTOMATION_NOTES, AUTOMATION_PARAMS, MENU_NOTE, MENU_NOTE_ROW };

/// @brief What a held edit pad holds: one note, or a square zoomed out past one note.
enum class PressKind : uint8_t { NOTE, BLURRED_SQUARE };

/// @brief A held press's place in the session: stable for the press's life, the key a host keys its caches by.
enum class PressSlot : uint8_t {};

/// @brief An encoder whose turns a hold can block.
enum class TurnAxis : uint8_t { HORIZONTAL, VERTICAL };

/// @brief One held edit pad and what it will do.
struct EditPress {
	uint8_t x = 0;                             ///< the pad's column
	uint8_t y = 0;                             ///< the pad's row
	project::NoteRowAddress row{};             ///< the row the press is on
	std::optional<int16_t> accidental_pitch{}; ///< the press is on this pitch's row, hidden behind `y`
	PressKind kind = PressKind::NOTE;
	uint32_t pos = 0;    ///< ticks: the note's start, or the square's
	uint32_t length = 0; ///< ticks: the note's length, or the square's
	/// ticks: a square's first note's start, which places the press among the targets; none for a press whose `pos`
	/// is its first note's (a note, or a square since moved to a note's start)
	std::optional<uint32_t> first_note{};
	uint8_t velocity = 0;
	uint8_t probability = 0;
	project::Iterance iterance{};
	project::FillMode fill = project::FillMode::OFF;
	bool delete_on_release = false; ///< a release with nothing else done deletes the note (or its tail)
	bool delete_on_scroll = false;  ///< a scroll while held deletes the note
	uint32_t pressed_ms = 0;        ///< the UI clock at the press
	bool operator==(const EditPress&) const = default;
};

/// @brief The selected row: its display row and the row itself (or, on a melodic clip, the pitch with no row yet).
struct SelectedRow {
	uint8_t y = 0;
	project::RowAddress row{};
	bool operator==(const SelectedRow&) const = default;
};

/// @brief Who holds what for note editing, and for whom. One per shell; every note surface reads and writes it. It
///        holds no model data and reads no clock: callers pass the UI clock in milliseconds.
class NoteEditSession {
public:
	/// @name Presses
	/// @{
	/// @brief Hold @p press. The first press of a hold stamps the hold's start and unblocks both axes; any press
	///        unblocks the vertical axis. A press refused because every slot is held is still the latest press.
	/// @return Its slot; none when every slot is held.
	[[nodiscard]] std::optional<PressSlot> press(const EditPress& press);
	/// @brief Let go of the press in @p slot. @return What it held; none for an empty slot.
	std::optional<EditPress> release(PressSlot slot);
	/// @brief Let go of every press.
	void end_all();
	/// @brief Every slot, held or not.
	[[nodiscard]] std::span<const std::optional<EditPress>, kMaxEditPresses> presses() const;
	/// @brief The press in @p slot, to change in place. Precondition: the slot is held.
	[[nodiscard]] EditPress& at(PressSlot slot);
	[[nodiscard]] size_t count() const;
	[[nodiscard]] size_t count_on_row(uint8_t y) const;
	/// @brief The held press furthest left (lowest x, then lowest slot).
	[[nodiscard]] std::optional<PressSlot> leftmost() const;
	/// @brief Whether the last press has been down for `kEditPadHoldMs` at @p now_ms.
	[[nodiscard]] bool held_long_enough(uint32_t now_ms) const;
	/// @brief The hold's first press; none once its last press has gone.
	[[nodiscard]] std::optional<uint32_t> first_press_ms() const;
	/// @brief The latest press, kept after the hold ends (a release's short-press test reads it).
	[[nodiscard]] std::optional<uint32_t> last_press_ms() const;
	/// @brief A turn changed the held notes: no held press deletes on release.
	void mark_turned();
	/// @}

	/// @name Turns a hold blocks
	/// @{
	void block_turns(TurnAxis axis);
	void unblock_turns(TurnAxis axis);
	[[nodiscard]] bool turns_blocked(TurnAxis axis) const;
	void horizontal_released(uint32_t now_ms);
	[[nodiscard]] std::optional<uint32_t> horizontal_released_ms() const;
	/// @}

	/// @name Audition
	/// @{
	/// @brief Row @p y's audition pad held, selecting @p row. The first audition of a hold unblocks both axes and
	///        clears `row_edited`. The press keeps `root_surface()` at this moment: a menu surface lying over the root
	///        does not take it.
	void audition_press(uint8_t y, project::RowAddress row);
	void audition_release(uint8_t y);
	/// @brief The root surface when row @p y's held audition began: its release goes to that surface's handler.
	[[nodiscard]] std::optional<NoteSurface> audition_owner(uint8_t y) const;
	void end_auditions();
	/// @brief The audition mode ended under audition pads still held (the sound editor leaves with no UI mode set):
	///        the rows stay held, but `auditioning()` is false until a press begins a hold again or the last pad lets
	///        go.
	void leave_audition_mode();
	[[nodiscard]] std::bitset<kNoteRowsOnScreen> auditioned_rows() const;
	/// @brief The row @p y's held audition named; none where no audition is held on @p y.
	[[nodiscard]] std::optional<project::RowAddress> auditioned_row(uint8_t y) const;
	/// @return Whether the audition mode is on: a row is held and the mode was not left.
	[[nodiscard]] bool auditioning() const;
	/// @return Auditioning while a row's audition is held, and notes held while a press is.
	[[nodiscard]] shell::Gestures gestures() const;
	/// @brief Select @p row at @p y without an audition (a scroll that follows the drum, a drum change).
	void select_row(uint8_t y, project::RowAddress row);
	[[nodiscard]] std::optional<SelectedRow> selected_row() const;
	void set_row_velocity(uint8_t y, std::optional<uint8_t> velocity);
	[[nodiscard]] std::optional<uint8_t> row_velocity(uint8_t y) const;
	void set_silent(bool silent);
	[[nodiscard]] bool silent() const;
	void mark_row_edited();
	[[nodiscard]] bool row_edited() const;
	/// @}

	/// @name The selected row's blink
	/// @{
	void start_blink();
	void stop_blink();
	void toggle_flash();
	[[nodiscard]] bool blinking() const;
	[[nodiscard]] bool flash_on() const;
	/// @}

	/// @name What a note edit acts on with no pad held
	/// @{
	/// @brief Keep @p press as a target too. A kept target on the same row, at the same place and of the same kind is
	///        replaced by it; with every slot kept and none matching, @p press is not kept.
	/// @return Whether @p press is kept.
	bool remember(const EditPress& press);
	void forget_remembered();
	[[nodiscard]] std::span<const EditPress> remembered() const;
	/// @brief The held presses' notes, or the remembered ones when none is held.
	[[nodiscard]] base::containers::FixedVector<project::NoteSpan, kMaxEditPresses> note_targets() const;
	/// @brief The leftmost of `note_targets()` in the clip, which a read shows: the one whose first note starts first
	///        (`first_note`, else `pos`; a press on a note's tail counts from the note's start), the first held or
	///        kept on a tie.
	[[nodiscard]] std::optional<project::NoteSpan> leftmost_target() const;
	/// @}

	/// @name Owner
	/// @{
	/// @brief @p surface takes note edits: a root surface replaces the root's, a menu surface lies over it.
	void take(NoteSurface surface);
	/// @brief @p surface gives them up, if it holds them: a menu surface lifts, a root surface leaves no root.
	void give_up(NoteSurface surface);
	/// @brief The menu surface if one lies over the root, else the root's; none with no clip view as root.
	[[nodiscard]] std::optional<NoteSurface> owner() const;
	[[nodiscard]] std::optional<NoteSurface> root_surface() const;
	/// @brief Have @p observer called after the owner may have changed (`take`, `give_up`, `reset`); it survives
	///        `reset`. The host uses it to tell the engine whether a note editor is up.
	void set_owner_observer(void (*observer)()) { owner_observer_ = observer; }
	/// @}

	/// @name The readout
	/// @{
	/// @brief The note readout every note surface shows a held value in and asks about (`services/note_readout.h`).
	[[nodiscard]] NoteReadout& readout() { return readout_; }
	[[nodiscard]] const NoteReadout& readout() const { return readout_; }
	/// @brief The MIDI or CV flash of the drum the readout last named (`services/drum_alert.h`).
	[[nodiscard]] DrumAlert& drum_alert() { return drum_alert_; }
	[[nodiscard]] const DrumAlert& drum_alert() const { return drum_alert_; }
	/// @}

	/// @brief Everything back to its first state (a song loaded or cleared), but the readout: the popup slot's, not
	///        the song's.
	void reset();

private:
	void notify_owner_changed() const {
		if (owner_observer_ != nullptr) {
			owner_observer_();
		}
	}

	std::array<std::optional<EditPress>, kMaxEditPresses> presses_{};
	std::optional<uint32_t> first_press_ms_{};
	std::optional<uint32_t> last_press_ms_{};
	std::bitset<2> blocked_{};
	std::optional<uint32_t> horizontal_released_ms_{};
	std::bitset<kNoteRowsOnScreen> auditioned_{};
	std::array<std::optional<NoteSurface>, kNoteRowsOnScreen> audition_owner_{};
	std::array<std::optional<project::RowAddress>, kNoteRowsOnScreen> audition_row_{};
	std::optional<SelectedRow> selected_{};
	std::array<std::optional<uint8_t>, kNoteRowsOnScreen> row_velocity_{};
	bool silent_ = false;
	bool audition_mode_left_ = false;
	bool row_edited_ = false;
	bool blinking_ = false;
	bool flash_on_ = false;
	base::containers::FixedVector<EditPress, kMaxEditPresses> remembered_{};
	std::optional<NoteSurface> root_{};
	std::optional<NoteSurface> menu_{};
	void (*owner_observer_)() = nullptr;
	NoteReadout readout_{};
	DrumAlert drum_alert_{};
};

} // namespace deluge::ui::scenes::services
