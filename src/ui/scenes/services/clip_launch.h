#pragma once

/// @file
/// @brief The session's launch grammar, shared by every root scene that shows session clips: a clip's status pad
///        (a tap launches or stops it at the next launch point, SHIFT at once, with X_ENC held it solos, with RECORD
///        held it record-arms), a section pad (a tap arms the section; SHIFT moves the clip to the next section; held
///        past 300 ms it edits the section's repeats with SELECT), RECORD held 500 ms into the record-arming view, the
///        arming view's blink, and the SELECT turn's next-section command. An arrangement track's status pad follows
///        the arranger's grammar over its track: a tap mutes it, X_ENC's solo hold solos it, RECORD held record-arms
///        it, the arming view arms it, and what the arranger holds decides between them (`ArrangerHold`).
///
/// One instance per root scene that uses it: the session's and the performance view's hold their own, so a section
/// held under one is not held under the other. The record-arming view is a `RecordArming`: each instance's own, or one
/// it shares (`share_arming`), as the arranger and the automation view's arranger context share the shell's one. The
/// model's side of every action is `bind::LaunchActions`.

#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/services/record_arming.h"
#include "ui/shell/scene.h"

#include <cstdint>
#include <optional>
#include <utility>

namespace deluge::ui::scenes::services {

/// @brief The session's launch grammar over `bind::LaunchActions`.
class ClipLaunch {
public:
	/// @brief The hold a section pad began, and whether it reached the repeats editor.
	struct HeldSection {
		uint8_t section = 0;
		uint32_t since_ms = 0;
		bool editing_repeats = false; ///< held past the hold time, or SELECT pressed: its release launches nothing
	};

	/// @brief What the arrangement scene holds as a track's status pad is pressed: the arranger's UI mode, which its
	///        status pad switches on. A clip's status pad ignores it.
	enum class ArrangerHold : uint8_t {
		NOTHING,      ///< nothing held: RECORD held arms, else the pad mutes
		SOLO_BUTTON,  ///< X_ENC pressed while nothing was held, and held since: the pad solos
		INSTANCE,     ///< an instance's pad held: the pad mutes, whatever else is held
		AUDITION,     ///< another row's audition pad held: the pad mutes, whatever else is held
		OWN_AUDITION, ///< this row's audition pad held: the pad does nothing
		OTHER,        ///< any other hold or mode (a stutter, a held button's own mode): the pad does nothing
	};

	/// @brief What the scene around the pads is doing, which the grammar branches on.
	struct Around {
		bool clip_held = false; ///< a clip's main pad is held (the session's held-clip mode)
		bool learning = false;  ///< MIDI learn is on: the scene learns, the grammar launches nothing
		ArrangerHold arranger = ArrangerHold::NOTHING; ///< a track's status pad only
	};

	/// @brief How long a section pad is held before it edits the section's repeats.
	static constexpr uint32_t kSectionHoldMs = 300;
	void set_ports(const bind::Ports* ports) { ports_ = ports; }
	/// @brief The record-arming view this grammar opens, ends and reads: @p shared, or this instance's own with none.
	void share_arming(RecordArming* shared) { shared_arming_ = shared; }
	/// @brief The record-arming view and the RECORD hold that opens it.
	[[nodiscard]] RecordArming& arming() { return shared_arming_ != nullptr ? *shared_arming_ : own_arming_; }
	[[nodiscard]] const RecordArming& arming() const {
		return shared_arming_ != nullptr ? *shared_arming_ : own_arming_;
	}

	/// @brief A clip's status pad pressed or released.
	/// @return Whether the pad was taken (a press always is; a release only when it ends a status hold).
	bool status_pad(project::ClipAddress clip, bool on, const shell::UiContext& ctx, Around around);
	/// @brief A track's status pad in the arrangement pressed or released, by `Around::arranger`: the arming view arms
	///        whatever is held; then a solo-button hold solos, an instance or another row's audition held mutes, this
	///        row's audition or any other mode does nothing, and with nothing held RECORD held arms (opening the arming
	///        view) or else the pad mutes.
	/// @return Whether the pad was taken (a press is, even one that does nothing; a release, which nothing waits for,
	///         is not).
	bool track_status_pad(project::TrackId track, bool on, const shell::UiContext& ctx, Around around);
	/// @brief A section pad of a clip in @p section pressed or released.
	/// @return Whether a repaint is due.
	bool section_pad(uint8_t section, project::ClipAddress clip, bool on, const shell::UiContext& ctx, Around around);
	/// @brief SELECT pressed: while a section is held, its repeats go to infinite (or, before the hold time, the
	///        editor opens).
	/// @return Whether a section hold took it.
	bool select_press();
	/// @brief SELECT turned: while a section is held, its repeats move by @p offset.
	/// @return Whether a section hold took it.
	bool select_turn(int8_t offset);
	/// @brief RECORD pressed or released with nothing held: the arming view's timer, or the view's end.
	/// @return Whether the arming view ended (a repaint is due).
	bool record_button(bool on, const shell::UiContext& ctx);
	/// @brief Advance the timers to @p now_ms: a section hold reaching the editor, RECORD reaching the arming view.
	/// @return Whether a repaint is due.
	bool tick(uint32_t now_ms, bool record_held);
	/// @brief When the next timer is due, if one is running.
	[[nodiscard]] std::optional<uint32_t> next_due_ms() const;

	[[nodiscard]] bool arming_view() const { return arming().open_now(); }
	/// @brief The arming view's blink phase: off as the view opens, flipping every `RecordArming::kArmingBlinkMs` the
	///        ticks pass.
	[[nodiscard]] bool arming_blink_on() const { return arming().blink_on(); }
	[[nodiscard]] std::optional<HeldSection> held_section() const { return held_section_; }
	[[nodiscard]] bool status_held() const { return status_held_; }
	/// @brief The status pad press latched a release action off (legacy's `performActionOnPadRelease` cleared): a
	///        held clip's tap no longer enters it.
	[[nodiscard]] bool consumed_clip_release() const { return consumed_clip_release_; }
	void clear_consumed_clip_release() { consumed_clip_release_ = false; }

	/// @brief A section pad held in the grid: its repeats edited at once (the Edit mode) or after the hold time (the
	///        Launch mode's green selection). SELECT edits them as a rows section hold's.
	void hold_section(uint8_t section, uint32_t now_ms, bool editing) {
		held_section_ = HeldSection{.section = section, .since_ms = now_ms, .editing_repeats = false};
		if (editing) {
			begin_repeats();
		}
	}
	/// @brief The grid's section hold ended.
	/// @return The hold, which arms its section on release if it never reached the editor.
	std::optional<HeldSection> release_section() { return std::exchange(held_section_, std::nullopt); }
	/// @brief The arming view ends, as a pending overdub made in it ends it.
	void end_arming_view() { arming().end(); }
	/// @brief The clip whose status pad is held, while one is: what SELECT opens CLIP SETTINGS on.
	[[nodiscard]] std::optional<project::ClipAddress> held_status_clip() const {
		return status_held_ ? status_clip_ : std::nullopt;
	}

	/// @brief End every hold: no section held, no repeats editor, no RECORD hold or arming view, no status hold.
	void release_all();

private:
	const bind::Ports* ports_ = nullptr;
	[[nodiscard]] bind::LaunchActions* actions() const { return ports_ != nullptr ? ports_->launch : nullptr; }
	/// @brief The held section's repeats popped up (legacy's `drawSectionRepeatNumber`): until the hold ends in the
	///        grid, for a moment in the rows.
	void show_repeats() const;
	/// @brief The held section's repeats editor opened, its repeats shown.
	void begin_repeats();
	std::optional<HeldSection> held_section_;
	RecordArming own_arming_;
	RecordArming* shared_arming_ = nullptr;
	bool status_held_ = false;
	std::optional<project::ClipAddress> status_clip_;
	bool consumed_clip_release_ = false;
};

} // namespace deluge::ui::scenes::services
