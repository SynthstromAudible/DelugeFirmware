#pragma once

/// @file
/// @brief The scenes' whole host interface: one pointer per port. The host builds one set; a spec builds its own
///        from fakes and leaves null whatever its scene does not use.

#include "ui/controls/facts.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/automation_edits.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_root.h"
#include "ui/scenes/bind/ports/card_actions.h"
#include "ui/scenes/bind/ports/card_facts.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/clip_notes.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/clip_writes.h"
#include "ui/scenes/bind/ports/device_actions.h"
#include "ui/scenes/bind/ports/device_settings.h"
#include "ui/scenes/bind/ports/drum_creator.h"
#include "ui/scenes/bind/ports/favourites.h"
#include "ui/scenes/bind/ports/indicators.h"
#include "ui/scenes/bind/ports/instrument_clip_root.h"
#include "ui/scenes/bind/ports/keyboard_columns.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/knob_holds.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/learn_sink.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/midi_devices.h"
#include "ui/scenes/bind/ports/midi_feedback.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/bind/ports/performance_params.h"
#include "ui/scenes/bind/ports/performance_root.h"
#include "ui/scenes/bind/ports/played_automation.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/bind/ports/preset_save.h"
#include "ui/scenes/bind/ports/root_steps.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/bind/ports/session_macros.h"
#include "ui/scenes/bind/ports/session_menus.h"
#include "ui/scenes/bind/ports/song_actions.h"
#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/bind/ports/song_preview.h"
#include "ui/scenes/bind/ports/song_save.h"
#include "ui/scenes/bind/ports/sound_facts.h"
#include "ui/scenes/bind/ports/sound_writes.h"
#include "ui/scenes/bind/ports/take_actions.h"
#include "ui/scenes/bind/ports/track_audition.h"
#include "ui/scenes/bind/ports/track_edits.h"
#include "ui/scenes/bind/ports/track_facts.h"
#include "ui/scenes/bind/ports/transport.h"
#include "ui/scenes/bind/ports/transport_actions.h"
#include "ui/scenes/bind/ports/ui_facts.h"
#include "ui/scenes/bind/ports/velocity_edits.h"
#include "ui/scenes/bind/ports/view_actions.h"
#include "ui/scenes/bind/ports/view_leds.h"
#include "ui/scenes/bind/ports/vu_meter.h"
#include "ui/scenes/bind/ports/waveforms.h"
#include "ui/scenes/bind/ports/write_sink.h"

namespace deluge::ui::scenes::services {
class Follow;
class NoteEditSession;
class RecordArming;
} // namespace deluge::ui::scenes::services

namespace deluge::ui::scenes::bind {

/// @brief Non-owning pointers to the ports a scene reads and writes through. A null pointer is a port the
///        holder's host does not provide; a scene that needs one checks it before use, as it would any optional
///        dependency.
struct Ports {
	const AudioFacts* audio{nullptr};  ///< the audio hardware's and engine's live facts
	const CardFacts* card{nullptr};    ///< the loads the card is running
	const UiFacts* ui{nullptr};        ///< the UI's modes, popups and display settings
	const SoundFacts* sound{nullptr};  ///< what a sound's record does not hold: its loads, state, cables and ranges
	const ClipFacts* clips{nullptr};   ///< what a clip's record does not hold: its play state and view state
	const TrackFacts* tracks{nullptr}; ///< the song's tracks and what its owners play that their records do not hold
	const ui::controls::Facts* controls{nullptr}; ///< what the knobs read: live param values, stutter, note tails
	ClipWrites* clip_writes{nullptr};             ///< where a scene's clip edits go
	SoundWrites* sound_writes{nullptr};           ///< where a scene's edits of a sound's sources go
	LearnSink* learn{nullptr};                    ///< where a scene's MIDI learns go
	MidiDevices* midi{nullptr};                   ///< the connected MIDI devices and their own settings
	WriteSink* writes{nullptr};                   ///< where a menu's setting, text and automation writes go
	ui::controls::Sink* controls_sink{nullptr};   ///< where the knobs' writes and an effect setting's exact word go
	DeviceSettings* device{nullptr};              ///< the device's own settings, by DEVICE row
	DeviceActions* device_actions{nullptr};       ///< the device's own actions: saving its settings, forgetting undo
	SongActions* song_actions{nullptr};           ///< the song's own actions, as the song context menus run them
	SongLoad* song_load{nullptr};                 ///< the song loader, as the song browser drives it
	SongSave* song_save{nullptr};                 ///< the song saver, as the save browser drives it
	PresetSave* preset_save{nullptr};             ///< the preset saver, as the save browser drives it
	PresetLoad* preset_load{nullptr};             ///< the preset loader, as the load browser drives it
	PatternLoad* pattern_load{nullptr};           ///< the pattern loader, as the pattern load browser drives it
	SongPreview* song_preview{nullptr};           ///< song preview pads, for the song browser
	MidiFeedback* midi_feedback{nullptr};         ///< MIDI follow's feedback to a controller
	PlayedAutomation* played_automation{nullptr}; ///< what played automation moved, shown
	const Transport* transport{nullptr};          ///< the transport's state
	TransportActions* transport_actions{nullptr}; ///< what the transport is asked to do
	const Waveforms* waveforms{nullptr};          ///< the waveforms the scenes draw, by address
	TakeActions* take_actions{nullptr};           ///< an input take's lifecycle
	Indicators* indicators{nullptr};              ///< the indicators a scene changes outside its frames
	KnobHolds* knob_holds{nullptr};               ///< the gold knobs' encoders, as a centre holds them
	ViewActions* view_actions{nullptr};           ///< the root view's actions
	const ViewLeds* view_leds{nullptr};           ///< the root view's answers for its LEDs
	RootViews* root_views{nullptr};               ///< what a root scene asks of the other root views and the menu
	SessionMacros* macros{nullptr};               ///< the song's session macros
	PerformanceParams* performance{nullptr};      ///< the song's FX params, as the performance view acts on them
	PerformanceLayouts* performance_layouts{nullptr};  ///< the performance view's layout file
	PerformanceRoot* performance_root{nullptr};        ///< the session or arranger under the performance view
	RootSteps* root_steps{nullptr};                    ///< the host's half of the root views' steps
	AutomationRoot* automation_root{nullptr};          ///< the host's half of the automation view's steps
	InstrumentClipRoot* instrument_clip_root{nullptr}; ///< the host's half of the instrument clip view's steps
	Lister* lister{nullptr};                           ///< lists the folder a browser shows
	CardActions* card_actions{nullptr};                ///< what a scene asks of the card's files
	Favourites* favourites{nullptr};                   ///< the browsers' favourites bank
	ClipNotes* clip_notes{nullptr};                    ///< plays a scene's pad notes on a clip's instrument
	ClipEdits* clip_edits{nullptr};                    ///< the clip-screen edits: scale mode, key, instrument, kit rows
	const KeyboardFacts* keyboard{nullptr};            ///< what the keyboard reads of its clip and incoming notes
	ClipScreen* clip_screen{nullptr};                  ///< a clip screen's arm bodies: browsers, menu, clear, presets
	KeyboardColumns* keyboard_columns{nullptr};        ///< what the keyboard's sidebar columns act on
	const SessionFacts* session{nullptr};              ///< what the session view reads of its clips and sections
	LaunchActions* launch{nullptr};                    ///< the session's launches, solos, record-arms and sections
	SessionEdits* session_edits{nullptr};              ///< the session's clip creation, cloning, removal and conversion
	TrackEdits* track_edits{nullptr};                  ///< a track's type, preset and colour
	SessionMenus* session_menus{nullptr};              ///< the session's clip menus' actions
	NoteEdits* note_edits{nullptr};                    ///< a note's and a row's own params
	NoteRowEdits* note_row_edits{nullptr};             ///< the held-audition row edits
	NoteWrites* note_writes{nullptr};                  ///< note placement: place, remove, tail and length, nudge, moves
	ClipCommands* clip_commands{nullptr};              ///< the clip screen's commands beyond ClipEdits
	DrumCreator* drum_creator{nullptr};                ///< a kit clip's drum creator
	NoteClipboard* note_clipboard{nullptr};            ///< copy and paste of a clip's notes and knob automation
	const ArrangementRows* arrangement{nullptr};       ///< the arrangement's tracks and instances
	ArrangementScroll* arrangement_scroll{nullptr};    ///< the arrangement's navigation and follow mode, written
	ArrangementEdits* arrangement_edits{nullptr};      ///< the arrangement's instance edits and time shifts, by id
	TrackAudition* track_audition{nullptr};            ///< a track's audition from its arrangement row
	/// @brief The shell's one note-edit session. Not a port: the shared state every note surface reads and writes,
	///        which the host owns and hands every scene with the ports.
	services::NoteEditSession* note_session{nullptr};
	const AutomationFacts* automation{nullptr};             ///< what the automation view shows, read by address
	AutomationSelection* automation_selection{nullptr};     ///< where the automation view's param selection goes
	AutomationEdits* automation_edits{nullptr};             ///< the automation editor's lane edits
	AutomationArrangement* automation_arrangement{nullptr}; ///< the arrangement context's frame and track screen
	const VelocityFacts* velocity_facts{nullptr};           ///< what the velocity editor reads of a row's squares
	VelocityEdits* velocity_edits{nullptr};                 ///< the velocity editor's sets, scales and ramps
	NoteHolds* note_holds{nullptr};                         ///< the model and the sound around held pads
	AuditionVoices* audition_voices{nullptr}; ///< the sound, the recording and the screen around audition pads
	/// @brief The shell's one arrangement follow. Not a port: the play-cursor follow the arranger and the automation
	///        view's arranger context share, which the host owns and hands every scene with the ports.
	services::Follow* follow{nullptr};
	/// @brief The shell's one record-arming view. Not a port: RECORD's hold and the arming view the arranger and the
	///        automation view's arranger context share, which the host owns and hands every scene with the ports.
	services::RecordArming* record_arming{nullptr};
	AutomationLeaves* automation_leaves{nullptr}; ///< the automation view's leaves no `RootViews` request performs
	const ClipRowFacts* clip_rows{nullptr};       ///< what an instrument clip's rows show on the main pads
	VuMeter* vu_meter{nullptr};                   ///< the song's VU meter, in a song view's sidebar
	/// @brief Whether every port the bind dispatch reads (audio, sound, tracks and controls) is present.
	/// @return True when all four are non-null.
	[[nodiscard]] bool has_bind_ports() const {
		return audio != nullptr && sound != nullptr && tracks != nullptr && controls != nullptr;
	}
	bool operator==(const Ports&) const = default;
};

/// @brief One port of an installed set, through a set that may not be installed.
/// @param ports  The set, or null when none is installed.
/// @param member The slot, as `&Ports::audio`.
/// @return The port, or null when no set is installed or the set has none.
template <typename Port>
[[nodiscard]] constexpr Port* port_of(const Ports* ports, Port* Ports::* member) {
	return ports != nullptr ? ports->*member : nullptr;
}

/// @brief Whether a record count-in or a stem export runs (the export from its start to its cancel or finish). Each was
///        an exclusive UI mode in `main` (`UI_MODE_RECORD_COUNT_IN`, `UI_MODE_STEM_EXPORT`), so a scene's "no mode"
///        test, and every mode list naming neither, refuses while this holds.
/// @param ports The installed set, or null.
/// @return Whether either runs; false with no set, or none of the two ports.
[[nodiscard]] inline bool engine_mode_active(const Ports* ports) {
	const Transport* const transport = port_of(ports, &Ports::transport);
	if (transport != nullptr && transport->count_in_active()) {
		return true;
	}
	const AudioFacts* const audio = port_of(ports, &Ports::audio);
	return audio != nullptr && audio->stem_export().value_or(StemExportProgress{.running = false}).running;
}

} // namespace deluge::ui::scenes::bind
