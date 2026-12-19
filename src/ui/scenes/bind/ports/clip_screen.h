#pragma once

/// @file
/// @brief What a clip screen's buttons do beyond the clip's own edits: the SAVE- and LOAD-held browsers, the menu,
///        clearing the clip, stepping through presets, a MIDI CC's selection, and what the screen shows of its
///        output. `services::ClipControls` decides which arm a press takes; the host runs that arm's body, the one
///        legacy's `InstrumentClipMinder` runs too.

#include "project/clip_address.h"
#include "project/track_kind.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief Which of SAVE and LOAD is held, waiting for the button that says what to save or load.
enum class SaveLoadHold : uint8_t { None, Save, Load };

/// @brief How a pattern load pastes: over the clip, without overwriting (CROSS SCREEN held), or keeping the pattern's
///        own scale (SCALE held).
enum class PatternPaste : uint8_t { Plain, NoOverwrite, NoScaling };

/// @brief Why a pattern browser did not open: a kit with no drum selected, not under affect-entire.
enum class PatternRefusal : uint8_t { NoDrum };

/// @brief What CLEAR cleared: the notes alone (the setting keeps the automation), or everything.
enum class ClearedWhat : uint8_t { Notes, Everything };

/// @brief The CC a gold knob's selection turn landed on: its name as the MIDI device names it (or its number), and
///        whether the clip automates it.
struct MidiCcName {
	std::string name;
	bool automated = false;
	bool operator==(const MidiCcName&) const = default;
};
/// @brief Why a selection turn found no CC: none unused is left.
enum class MidiCcRefusal : uint8_t { NoneUnused };
/// @brief A selection turn: the CC landed on, nothing (no knob is choosing a CC), or why none.
using MidiCcTurn = std::expected<std::optional<MidiCcName>, MidiCcRefusal>;

/// @brief What the clip screen shows of its output, every word finished by the host: the type, the name (an unnamed
///        MIDI or CV output's channel, or legacy's "Lower", "Upper", "Transpose", "1 and 2"), and the clip's line.
struct ClipScreenName {
	std::string_view type_text; ///< "SYNTH", "KIT", "MIDI", "CV"
	std::string_view name;
	std::string_view info; ///< "Section N", or "N: name"
};

/// @brief How SELECT opens the menu: over the clip, or (from the automation view's arrangement context) over the song;
///        and whether a note is held under pad selection there, which opens the note editor's root.
struct MenuOpening {
	bool arrangement = false;
	bool note_editor = false;
	bool operator==(const MenuOpening&) const = default;
};

/// @brief The clip screen's arm bodies. The app runs each as legacy does; a spec records them.
class ClipScreen {
public:
	virtual ~ClipScreen() = default;
	/// @brief Which of SAVE and LOAD is held.
	[[nodiscard]] virtual SaveLoadHold hold() const = 0;
	/// @brief The held SAVE or LOAD has been used: it no longer waits, its LED off.
	virtual void end_hold() = 0;
	/// @brief SAVE + the button of the clip's own kind: the preset save browser.
	virtual bool open_preset_save() = 0;
	/// @brief SAVE + X: the pattern save browser.
	/// @param affect_entire Whether the kit's affect-entire is on, which saves the whole kit's pattern.
	/// @return Whether it opened, or `NoDrum` for a kit with no drum selected and @p affect_entire off.
	virtual std::expected<bool, PatternRefusal> open_pattern_save(bool affect_entire) = 0;
	/// @brief SAVE or LOAD + a gold knob's button on a MIDI clip: the MIDI device definition browser.
	virtual bool open_midi_device_browser(bool save) = 0;
	/// @brief LOAD + X: playback stopped, the pattern load browser pasting as @p paste.
	/// @param affect_entire Whether the kit's affect-entire is on, which loads onto the whole kit.
	/// @return Whether it opened, or `NoDrum` for a kit with no drum selected and @p affect_entire off.
	virtual std::expected<bool, PatternRefusal> open_pattern_load(PatternPaste paste, bool affect_entire) = 0;
	/// @brief LOAD + SYNTH, KIT or MIDI: the preset load browser for @p kind, refused (false) where the clip would
	///        change to or from a kit while it or its output holds notes.
	virtual bool open_preset_load(project::TrackKind kind) = 0;
	/// @brief SELECT: the clip's menu (the kit's global FX when affect-entire), its root as @p opening says. Opening a
	///        clip's root wipes the undo log; the song's does not.
	virtual bool open_menu(MenuOpening opening = {}) = 0;
	/// @brief BACK with the horizontal encoder held: the clip cleared, its notes or all of it as the setting says.
	/// @return Which it cleared.
	virtual ClearedWhat clear_clip() = 0;
	/// @brief A select turn on a clip screen: the next or previous preset of the clip's kind.
	virtual void navigate_presets(int8_t offset) = 0;
	/// @brief Whether a gold knob's CC is being chosen (a MIDI clip's knob button held), and the turn that chooses it:
	///        the next CC, or with SELECT held the next unused one.
	[[nodiscard]] virtual bool selecting_midi_cc() const = 0;
	virtual MidiCcTurn turn_midi_cc(int8_t offset, bool select_held) = 0;
	/// @brief What the screen shows of @p clip's output.
	[[nodiscard]] virtual ClipScreenName name(project::ClipAddress clip) const = 0;
	/// @brief Whether @p clip edits wrap (CROSS SCREEN's LED).
	[[nodiscard]] virtual bool wrap_editing(project::ClipAddress clip) const = 0;
	/// @return The song's root note and scale, as the scenes show them (SCALE held in scale mode, or scale mode
	///         entered): `services::show_key`.
	[[nodiscard]] virtual std::string key_name() const = 0;
	/// @brief SHIFT + SCALE in scale mode: the song's list of scales.
	virtual bool open_scale_list() = 0;
};

} // namespace deluge::ui::scenes::bind
