#pragma once

/// @file
/// @brief What the automation scene shows, read by address: a lane over a window, the overview's shortcut pads, the
///        params the select encoder walks, and the editor's screen text; and where the scene's param selection goes.
///
/// Q-format: a lane's column holds a display position, a plain integer on the pad grid's scale (0..128 for a unipolar
/// or bipolar lane, -128..128 for a cable's depth); a knob position is the display position less 64. Neither is fixed
/// point (`automation::ValueScale`'s units). The lane's stored word (Q31, Q30 for a cable's depth) stays in the host.
///
/// Owners, as `owner_of` answers them: the song (`SONG`, its own params); an audio clip, a MIDI clip and a CV clip
/// (`CLIP` owners, no `clip_id`); a synth (`SOUND`), a kit under affect-entire (`KIT_AFFECT_ENTIRE`) and a kit's
/// selected row (`KIT_ROW`, a `DRUM` owner), each with the clip whose lanes they are as `clip_id`. A kit with no row
/// selected and affect-entire off is a `KIT_ROW` owner naming the kit itself, and an instrument clip whose output no
/// song has adopted (it has no id) a `KIT_ROW` owner naming the clip: a `KIT_ROW` owner that is not a `DRUM` has no
/// params here.

#include "project/clip_address.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/root_views.h" // ShortcutPad

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief The pad grid the overview and a lane span.
/// @{
inline constexpr size_t kLaneColumns = 16;
inline constexpr size_t kShortcutRows = 8;
/// @}

/// @brief One column of a lane: its value at the column's middle.
struct LaneColumn {
	int32_t display = 0; ///< display position (not fixed point; `automation::ValueScale`'s units)
	bool operator==(const LaneColumn&) const = default;
};

/// @brief A lane over the 16 columns of a window.
struct LaneFacts {
	LaneShape shape = LaneShape::Unipolar;
	bool automated = false;
	bool midi_range = false; ///< the owner sends MIDI
	/// The columns a pad reads and writes: none past the effective length, nor on a triplets view's undefined square.
	std::array<std::optional<LaneColumn>, kLaneColumns> columns{};
	/// What each column `columns` leaves none shows under the undefined-area grey, drawn where no grey covers it (a
	/// transition's frames): its value at its middle as `main` reckons it, so past the end, where the middle goes
	/// negative, the lane's value now.
	std::array<std::optional<LaneColumn>, kLaneColumns> under_grey{};
	int32_t effective_length = 0; ///< ticks
	int32_t knob_max = 64;        ///< the highest knob position a gold turn reaches: 63 on a MIDI CC's own lane
	bool held = true;             ///< the model holds the lane; false for a cable its sound does not hold yet
	bool shows_middle = false;    ///< the param shows its middle: a gold turn across it stops there
	bool operator==(const LaneFacts&) const = default;
};

/// @brief How far the editor's timeline reaches: the clip's (or the arrangement's) longest length and coarsest zoom.
struct TimelineLimits {
	uint32_t max_length = 0; ///< ticks
	uint32_t max_zoom = 0;   ///< ticks a column
	/// Ticks: the clip's own loop length, which a length turn starts from; a note row of its own length may reach past
	/// it, into `max_length`. The arrangement's is its length.
	uint32_t loop_length = 0;
	bool operator==(const TimelineLimits&) const = default;
};

/// @brief A param's name and value as the editor's screen shows them.
struct ParamLabel {
	std::string name; ///< the param's name, or a cable's "source -> destination" path
	bool operator==(const ParamLabel&) const = default;
};

/// @brief A value as the editor's screen draws it: one number centred, or a range's two ends, `L: <left>` at the
///        left edge and `R: <right>` at the right (`main`'s `renderAutomationEditorDisplayOLED`).
struct ValueText {
	std::string left;                 ///< the number alone, or the range's `L: <left>`
	std::optional<std::string> right; ///< the range's `R: <right>`; none for one value
	bool operator==(const ValueText&) const = default;
};

/// @brief The overview's marks, `[x][y]`.
using ShortcutMarks = std::array<std::array<ShortcutMark, kShortcutRows>, kLaneColumns>;

class AutomationFacts {
public:
	virtual ~AutomationFacts() = default;
	/// @brief The lane @p address names over @p window; none when the owner has no such param. An unautomated lane
	///        answers its current value in every column; a cable the sound does not hold yet answers as an unautomated
	///        depth of zero. A column past the effective length, or on a triplets view's undefined square, is in
	///        `under_grey` and none in `columns`.
	[[nodiscard]] virtual std::optional<LaneFacts> lane(const project::ParamAddress& address,
	                                                    LaneWindow window) const = 0;
	/// @brief The lane's knob position at @p pos (ticks), for the knob edits and the OLED.
	[[nodiscard]] virtual std::optional<int32_t> knob_at(const project::ParamAddress& address, int32_t pos) const = 0;
	/// @brief The lane's knob position at the knobs' position (a held region's start, else the clip's start), or its
	///        value now while the song plays.
	[[nodiscard]] virtual std::optional<int32_t> shown_knob(const project::ParamAddress& address) const = 0;
	/// @brief The lane's knob position a turn of the encoders with no pad held starts from: the value it edits, as a
	///        gold knob reads it (the clip value under automation, #5425).
	[[nodiscard]] virtual std::optional<int32_t> control_knob(const project::ParamAddress& address) const {
		return shown_knob(address);
	}
	/// @brief The lane's knob position a control shows with no position selected (#5425's getValueToShow): the value
	///        playing while its clip plays its automation, else the clip value a turn edits.
	[[nodiscard]] virtual std::optional<int32_t> followed_knob(const project::ParamAddress& address) const {
		return control_knob(address);
	}
	/// @brief The overview: each shortcut pad's mark for @p owner, `[x][y]`.
	[[nodiscard]] virtual ShortcutMarks overview(const LaneOwner& owner) const = 0;
	/// @brief A MIDI owner's CC on pad (@p x, @p y), as `main`'s overview lays them out; none for an empty pad.
	[[nodiscard]] virtual std::optional<uint8_t> midi_cc_at(uint8_t x, uint8_t y) const = 0;
	/// @brief The param on shortcut pad (@p x, @p y) for @p owner; none for a pad that names none here.
	[[nodiscard]] virtual std::optional<project::ParamTarget> param_at(const LaneOwner& owner, uint8_t x,
	                                                                   uint8_t y) const = 0;
	/// @brief The shortcut pad of @p target for @p owner, which blinks while it is selected; none for a cable.
	[[nodiscard]] virtual std::optional<ShortcutPad> shortcut_of(const LaneOwner& owner,
	                                                             project::ParamTarget target) const = 0;
	/// @brief The params the select encoder walks for @p owner, in legacy's order: the globals or the non-globals with
	///        the owner's cables after them, a MIDI owner's CCs, a CV owner's expression params. A right turn steps
	///        forward, wrapping at the end.
	[[nodiscard]] virtual std::vector<project::ParamTarget> walk(const LaneOwner& owner) const = 0;
	/// @brief Whether AFFECT ENTIRE's LED is lit over @p clip: an instrument clip's own affect-entire, whatever its
	///        output; an audio clip always.
	/// @param clip The clip; none for the current clip.
	[[nodiscard]] virtual bool affect_entire(std::optional<project::ClipAddress> clip) const = 0;
	/// @brief How far @p clip's timeline reaches, as the editor scrolls and zooms over it.
	/// @param clip The clip; none for the current clip.
	[[nodiscard]] virtual TimelineLimits timeline_limits(std::optional<project::ClipAddress> clip) const = 0;
	/// @brief The owner the current clip's selection names (a kit's selected row, or the kit under affect-entire).
	/// @param clip        The clip; none for the current clip.
	/// @param arrangement The song's own params, whatever @p clip names.
	[[nodiscard]] virtual LaneOwner owner_of(std::optional<project::ClipAddress> clip, bool arrangement) const = 0;
	/// @brief The shortcut pad the owner's selected param blinks on: the pad it was selected by, or its shortcut;
	///        none where it has none (a cable the walk selected).
	[[nodiscard]] virtual std::optional<ShortcutPad> selected_shortcut(const LaneOwner& owner) const = 0;
	/// @brief The clip's (or the song's) last selected param, which the scene opens on.
	[[nodiscard]] virtual std::optional<project::ParamTarget> selected(const LaneOwner& owner) const = 0;
	/// @brief Whether the view's param editor is what it shows: the current clip's selected param, or on the
	///        arrangement the song's, names a param. The model's answer, which a select or a clear writes before the
	///        scene follows it, so the knobs and mod LEDs those writes set read the editor they lead to.
	[[nodiscard]] virtual bool param_editor_selected() const = 0;
	[[nodiscard]] virtual ParamLabel label(const project::ParamAddress& address) const = 0;
	/// @brief The value text for one knob position, or for a range's two, through the param's descriptor mapping. A
	///        MIDI owner's number is its display position.
	[[nodiscard]] virtual ValueText value_text(const project::ParamAddress& address, int32_t knob,
	                                           std::optional<int32_t> right_knob) const = 0;
	/// @brief A MIDI owner's name for @p cc (its label, or the number).
	[[nodiscard]] virtual std::string cc_name(const LaneOwner& owner, uint8_t cc) const = 0;
	/// @brief A MIDI owner's own label for @p cc, empty where it has none: the name its rename opens on.
	[[nodiscard]] virtual std::string cc_label(const LaneOwner& owner, uint8_t cc) const = 0;
};

/// @brief The gold knobs' indicators as `indicator_leds::setKnobIndicatorLevel` takes them: each a level 0-128 (the
///        knob position offset by 64; a cable's depth folded about its middle), drawn centred for a bipolar param.
struct KnobIndicators {
	std::array<uint8_t, 2> levels{}; ///< the left (lower) knob's, then the right (upper) knob's
	bool bipolar = false;
	bool operator==(const KnobIndicators&) const = default;
};

/// @brief Where the scene's param selection goes: the clip's (or the song's) last selected param, which
///        `AutomationFacts::selected` reads back.
class AutomationSelection {
public:
	virtual ~AutomationSelection() = default;
	/// @brief Select @p target on @p owner's clip (on the song for the song's owner), as a menu on it selects it in
	///        the view: the knob indicators on its value, its shortcut pad remembered.
	/// @param pad The pad it was pressed on, kept as its shortcut (a shortcut cable's too); none to find its shortcut.
	virtual void select_param(const LaneOwner& owner, project::ParamTarget target, std::optional<ShortcutPad> pad) = 0;
	/// @brief Clear @p owner's clip's (or the song's) selection, as the view going back to its overview clears it: no
	///        param, no shortcut pad, the knob indicators and mod LEDs on the knobs' own params.
	virtual void clear_param(const LaneOwner& owner) = 0;
	/// @brief @p owner's clip's velocity editor selected: no param, @p pad kept as its shortcut, which the clip's next
	///        opening resumes the note editor from.
	virtual void select_note_velocity(const LaneOwner& owner, ShortcutPad pad) = 0;
	/// @brief The knobs' region moved to @p pos (ticks) of @p address's lane, as a pad the editor selects points
	///        them: what the knobs' writes and the screen's value read. Nothing moves where the knobs are on another
	///        owner.
	virtual void point_knobs(const project::ParamAddress& address, int32_t pos) = 0;
	/// @return The gold knobs' indicators for @p address's lane with the left knob on @p left and the right on @p right
	///         (knob positions; a range's two ends, else one value on both), as `main`'s editor shows the value it
	///         writes or points at. None to leave the indicators alone: while an indicator blinks or the knobs act on
	///         another timeline, and, with @p unless_played, while the song plays the lane's automation (the playhead
	///         moves the knobs' value there). None by default.
	[[nodiscard]] virtual std::optional<KnobIndicators>
	knob_indicators(const project::ParamAddress& address, int32_t left, int32_t right, bool unless_played) const {
		(void)address;
		(void)left;
		(void)right;
		(void)unless_played;
		return std::nullopt;
	}
	/// @brief The view back on top after a scene over it closed: the mod LEDs set again, the CLIP LED's blink starting
	///        over, as `main`'s `focusRegained` sets them. Nothing by default.
	virtual void view_resumed() {}
};

/// @brief What the screen shows of a track while its row is auditioned: its type and its name, every word finished.
struct TrackScreen {
	std::string type_text; ///< "SYNTH", "KIT", "MIDI", "MPE", "CV", "AUDIO", as the track's kind and channel name it
	std::string name;      ///< the track's name, or an unnamed one's channel or slot
	bool operator==(const TrackScreen&) const = default;
};

/// @brief One row's tick square in the arrangement: where the play cursor is and how the row shows it.
struct ArrangementTick {
	uint8_t col = 255;      ///< the column, 255 for none
	bool muted = false;     ///< the row's track is muted: the square takes the muted colour
	bool recording = false; ///< the row's track records into the arrangement: the square is red
	bool operator==(const ArrangementTick&) const = default;
};

/// @brief The automation view's arrangement context beyond the arrangement's rows.
class AutomationArrangement {
public:
	virtual ~AutomationArrangement() = default;
	/// @brief One frame of the arrangement under the automation view, through the arranger's frame routine for another
	///        root: the screen kept on the play cursor by the shared `services::Follow` in the follow mode (the follow
	///        ending as the cursor leaves the screen), the play cursor's squares, the VU meter.
	virtual void arrangement_frame() = 0;
	/// @brief What the screen shows of @p track while its row is auditioned.
	[[nodiscard]] virtual TrackScreen track_screen(project::TrackId track) const = 0;
	/// @brief The tick squares the arranger's last frame chose, one per row top-down: `main`'s automation view showed
	///        the arranger's under this context.
	[[nodiscard]] virtual std::array<ArrangementTick, 8> ticks() const = 0;
	/// @brief The track the arranger holds by its sidebar's audition pad under this context (a press the view handed
	///        it, a new track's row): the screen shows its names while it is held.
	[[nodiscard]] virtual std::optional<project::TrackId> arranger_held_track() const { return std::nullopt; }
	/// @brief Whether the song's VU meter is on, whatever the knobs show: the tracks' sidebar takes no press then.
	///
	/// main's automation `padAction` refuses an arrangement sidebar press on `View::displayVUMeter` alone, the setting,
	/// before it looks at the pad. `ArrangementRows::vu_meter()` asks more, whether the meter is drawn (the knobs on
	/// level and pan, or a clip's knobs already showing it), which is what the sidebar's colours follow; a press
	/// refused under a meter the knobs hide is legacy's, kept.
	[[nodiscard]] virtual bool vu_meter_on() const = 0;
	/// @brief A track's row auditioned (@p held) or let go: the UI mode the arranger's audition holds, which the
	///        buttons, the knobs and the session's launches read.
	virtual void row_audition_changed(bool held) { (void)held; }
	/// @brief Whether a row's audition is held, the view's own or the arranger's on a row with no track: the UI mode
	///        `main`'s leaves and pads wait for.
	[[nodiscard]] virtual bool row_audition_held() const = 0;
};

/// @brief Where the automation view goes when it is left for a view no `RootViews` request reaches as it does: each
///        performed after the shell's tick, as `RootViews`' requests are.
class AutomationLeaves {
public:
	virtual ~AutomationLeaves() = default;
	/// @brief Back to the arranger from the arrangement context (CLIP or SESSION there), its navigation as it is.
	virtual void back_to_arranger() = 0;
	/// @brief The audio clip view on the current clip (CLIP in an audio clip's context).
	virtual void to_audio_clip() = 0;
};

} // namespace deluge::ui::scenes::bind
