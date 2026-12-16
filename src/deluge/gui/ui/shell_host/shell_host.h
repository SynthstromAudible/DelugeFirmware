#pragma once

/// @file
/// @brief The app's implementations of the scenes' ports, one per file in this directory, and the one set of ports
///        built from them. Only these files name the legacy runtime objects the scenes read.

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "model/edits/note_params.h"
#include "plugin/types/sync.h"
#include "project/clip_address.h"
#include "project/controller_mapping.h"
#include "project/drum_type.h"
#include "project/fx_chain.h"
#include "project/mapping_table.h"
#include "project/midi_command.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "serialization/value.h"
#include "ui/controls/facts.h"
#include "ui/controls/knob_focus.h"
#include "ui/controls/sink.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/automation_edits.h"
#include "ui/scenes/bind/ports/automation_facts.h"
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
#include "ui/scenes/bind/ports/keyboard_columns.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/knob_holds.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/learn_sink.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/midi_devices.h"
#include "ui/scenes/bind/ports/midi_feedback.h"
#include "ui/scenes/bind/ports/note_edits.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/bind/ports/performance_params.h"
#include "ui/scenes/bind/ports/performance_root.h"
#include "ui/scenes/bind/ports/played_automation.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/bind/ports/preset_save.h"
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
#include "ui/scenes/bind/ports/waveforms.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/menu/context.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::gui::save {
struct DocumentJob;
}

class AudioClip;
class Clip;
class Drum;
class Output;
class Instrument;
class InstrumentClip;
class Kit;
class NoteRow;
class SampleRecorder;
class SoundDrum;
class UI;
enum class OutputType : uint8_t;
class Sample;

namespace deluge::bridge {
struct RowTarget;
} // namespace deluge::bridge

namespace deluge::storage {
struct PresetRequest;
struct AcquireResult;
} // namespace deluge::storage

namespace deluge::edits {
class Edit;
class ReversibleEdit;
struct StepOpening;
} // namespace deluge::edits
namespace deluge::ui::shell {
struct SceneId;
} // namespace deluge::ui::shell

namespace deluge::gui::shell_host {

/// @brief The identity a waveform's info carries for @p sample: its lifetime serial (`Sample::serial`), so another
///        file, a take, or a sample constructed later in the same memory has another. Never 0.
[[nodiscard]] uint64_t waveform_identity(const ::Sample& sample);

/// @brief The host's AudioFacts.
[[nodiscard]] const deluge::ui::scenes::bind::AudioFacts& audio_facts();
/// @brief The host's CardFacts.
[[nodiscard]] const deluge::ui::scenes::bind::CardFacts& card_facts();
/// @brief The host's Lister: a folder listed whole through the directory channel, for the browser that is up.
[[nodiscard]] deluge::ui::scenes::bind::Lister& lister();

/// @return The song instrument a listing entry names (`bind::ListingEntry::instrument`), or null for 0.
[[nodiscard]] Instrument* instrument_of(uint64_t id);
/// @brief The host's CardActions: the card's file actions, each the legacy step it names.
[[nodiscard]] deluge::ui::scenes::bind::CardActions& card_actions();
/// @brief The host's Favourites: the bank `favouritesManager` holds, which the legacy browsers show too.
[[nodiscard]] deluge::ui::scenes::bind::Favourites& favourites();
/// @brief The host's UiFacts.
[[nodiscard]] const deluge::ui::scenes::bind::UiFacts& ui_facts();

/// @brief The host's SoundFacts.
[[nodiscard]] const deluge::ui::scenes::bind::SoundFacts& sound_facts();

/// @brief The host's ClipFacts.
[[nodiscard]] const deluge::ui::scenes::bind::ClipFacts& clip_facts();

/// @brief The host's TrackFacts.
[[nodiscard]] const deluge::ui::scenes::bind::TrackFacts& track_facts();

/// @brief The host's controls::Facts: the knobs' reads.
[[nodiscard]] const deluge::ui::controls::Facts& control_facts();

/// @brief The host's ClipWrites: the clip edits, applied to the current song.
[[nodiscard]] deluge::ui::scenes::bind::ClipWrites& clip_writes();

/// @brief The host's SoundWrites: the sound's source edits, applied to the current song.
[[nodiscard]] deluge::ui::scenes::bind::SoundWrites& sound_writes();

/// @brief The host's LearnSink: the learns, applied to the current song.
[[nodiscard]] deluge::ui::scenes::bind::LearnSink& learn_sink();

/// @brief The host's MidiDevices: the cables `MIDIDeviceManager` keeps, and their own settings.
[[nodiscard]] deluge::ui::scenes::bind::MidiDevices& midi_devices();

/// @brief The host's DeviceSettings: the device's own settings where it keeps them (the flash settings, the pad
///        controller's play cursor), each stored with the side effects its menu item has. Nothing is saved on a write.
[[nodiscard]] deluge::ui::scenes::bind::DeviceSettings& device_settings();

/// @brief The host's DeviceActions: the device's own actions, each the legacy call it names.
[[nodiscard]] deluge::ui::scenes::bind::DeviceActions& device_actions();

/// @brief The host's SongActions: the song's own actions, each the legacy song menu's call.
[[nodiscard]] deluge::ui::scenes::bind::SongActions& song_actions();
/// @brief A stem export of the song's tracks begun, or its mixdown when the export settings ask for one: RECORD with
///        SAVE held, from the arranger.
void start_stem_export();

/// @brief The host's SongLoad: the song browser's loads, through `songLoader`.
[[nodiscard]] deluge::ui::scenes::bind::SongLoad& song_load();
/// @brief The host's SongSave: the save browser's saves, through `songSaver`.
[[nodiscard]] deluge::ui::scenes::bind::SongSave& song_save();
/// @brief The host's PresetSave: the preset and kit-row saves, through `documentSaver`.
[[nodiscard]] deluge::ui::scenes::bind::PresetSave& preset_save();
/// @brief Bind the preset saver to what the save browser about to open saves: the instrument, or a kit row's sound.
void bind_preset_save(const deluge::gui::save::DocumentJob& job);
/// @brief The host's PresetLoad: the preset load browser's loads, through `instrumentLoad` and the browse session.
[[nodiscard]] deluge::ui::scenes::bind::PresetLoad& preset_load();
/// @brief Bind the preset loader to the visit about to open: loading @p type over @p instrument, played by @p clip
///        (null from the arranger or session).
void bind_preset_load_instrument(OutputType type, Instrument* instrument, InstrumentClip* clip);
/// @brief Bind the preset loader to loading a synth into the kit row @p row of @p kit, played by @p clip; @p drum is
/// the
///        row's sound, or null.
void bind_preset_load_kit_row(Instrument* kit, InstrumentClip* clip, SoundDrum* drum, const NoteRow& row);

/// @brief The host's PatternLoad: the pattern load browser's reads, through `patternLoader`.
[[nodiscard]] deluge::ui::scenes::bind::PatternLoad& pattern_load();
/// @brief Bind the pattern loader to the visit about to open: the clip's row and the paste mode.
void bind_pattern_load(deluge::ui::scenes::bind::PatternRow row, deluge::ui::scenes::bind::PasteMode mode);

/// @return The menu context the MIDI device definition browser reads the current clip's track through: the one the
///         track's menu would open with.
[[nodiscard]] deluge::ui::scenes::menu::MenuContext midi_device_load_context();
/// @brief The host's SongPreview: a song file's preview pads, read through the prefix channel.
[[nodiscard]] deluge::ui::scenes::bind::SongPreview& song_preview();
/// @brief How long a song preview's read may go unanswered before it gives up with `Error::SD_CARD`: the channel stall
///        bound scaled to a reader re-asked about every 15 ms.
inline constexpr uint64_t kSongPreviewStallUs = 9'000'000;

/// @brief Replace the song with a new default one now, tearing every UI down: CLEAR SONG's OK, which the song actions
///        queue for `runPendingSongActions`. Must not run inside a shell's tick.
void clearSong();

/// @brief Run what the song actions queued for outside any tick: the clear-song menu's OK. The app's drain calls it.
void runPendingSongActions();

/// @return Whether a song action is queued for `runPendingSongActions`.
[[nodiscard]] bool songActionsPending();

/// @brief Drop what the song actions queued, unrun: a spec that queued a clear over a song it owns.
void forgetPendingSongActions();

/// @brief The host's MidiFeedback: MIDI follow's feedback, read and sent through the `midiFollow` engine.
[[nodiscard]] deluge::ui::scenes::bind::MidiFeedback& midi_feedback();
/// @brief The host's PlayedAutomation: the automation editor, the root's knob indicators and the sound menu.
[[nodiscard]] deluge::ui::scenes::bind::PlayedAutomation& played_automation();

/// @brief The host's Transport: playback, the clocks, recording and the metronome from `playbackHandler`, what undo
///        allows from `actionLogger`, and the current song's pending overdubs.
[[nodiscard]] const deluge::ui::scenes::bind::Transport& transport();

/// @brief The host's TransportActions: each the call the legacy buttons make, popups included.
[[nodiscard]] deluge::ui::scenes::bind::TransportActions& transport_actions();

/// @brief The host's Waveforms: the samples a song's ranges and audio clips, the browser's preview and the slicer
///        hold, with the columns read lately kept per sample.
[[nodiscard]] const deluge::ui::scenes::bind::Waveforms& waveforms();

/// @brief The host's TakeActions: the recorder screen's input take, one recorder held from begin to finish or orphan.
[[nodiscard]] deluge::ui::scenes::bind::TakeActions& take_actions();

/// @brief The take `take_actions` holds.
/// @return The recorder, or null when no take is held.
[[nodiscard]] ::SampleRecorder* input_take();

/// @brief The host's Indicators: the pads' tick squares, through `PadLEDs`.
[[nodiscard]] deluge::ui::scenes::bind::Indicators& indicators();
/// @brief The gold knobs' centre holds, on the board's encoders.
[[nodiscard]] deluge::ui::scenes::bind::KnobHolds& knob_holds();
/// @brief The root view's answers for the AFFECT ENTIRE, CLIP and SESSION LEDs.
[[nodiscard]] deluge::ui::scenes::bind::ViewLeds& view_leds();
/// @brief Set the knobs' LEDs again, as main's `View::setModLedStates` call there did: the blinks they declare start
///        their phase over (`ModKnobs::rewrite_leds`).
void rewrite_view_leds();
/// @brief Send the knobs' LEDs again on the next frame, whatever the shell last sent: legacy may have set them since.
void resend_view_leds();

/// @brief The host's ViewActions: each the call the legacy opener it names makes on the root view.
[[nodiscard]] deluge::ui::scenes::bind::ViewActions& view_actions();

/// @brief Open @p scene, its context bound already: pushed over the open guest, or in a new guest over the view, as
///        legacy opens a UI with no editor (its close saves no settings and leaves the UI mode alone); whatever popup
///        legacy's display holds does not stay over it.
/// @return Whether the scene came up; on false the caller unbinds what it bound for it.
[[nodiscard]] bool open_guest_scene(const deluge::ui::shell::SceneId& scene);

/// @brief The host's RootViews: each the call the audio clip view's own arm makes to leave the clip or open a menu.
[[nodiscard]] deluge::ui::scenes::bind::RootViews& root_views();
/// @name The legacy clip views' switches to each other, performed now as `root_views()` performs them after a tick
/// @{
/// @brief The instrument clip view's CLIP arm: the automation view as `to_automation(AutomationEntry{})` opens it.
void open_automation_from_clip();
/// @brief The instrument clip view's velocity-editor shortcut at (@p x, @p y) with an audition held: the automation
///        view's `NOTE_VELOCITY` entry; a kit under affect-entire opens folded.
void open_automation_note_velocity(uint8_t x, uint8_t y);
/// @brief Whether (@p x, @p y) is the velocity-editor shortcut, which with an audition held opens the automation
///        view's note editor on velocity.
///        Takes the int32 a saved shortcut is held in, so a value no pad has is no shortcut.
[[nodiscard]] bool velocity_shortcut_at(int32_t x, int32_t y);
/// @brief The automation view's CLIP back to the instrument clip view, as `to_instrument_clip()` opens it.
void open_instrument_clip();
/// @brief The kit's selected drum changed while the automation view is the current UI on its params (or overview)
///        with affect-entire off: its selection goes back to the overview, now, inside the drum change, as the
///        view's own audition and mute pads reset it.
void automation_params_drum_changed();
/// @}
/// @brief The automation view's leaves no `root_views()` request performs as it does, after the tick as they are.
[[nodiscard]] deluge::ui::scenes::bind::AutomationLeaves& automation_leaves();

/// @brief The session the root view (from the performance view).
void sessionAsRoot();
/// @brief Into @p clip's view from the session (`transitionToViewForClip`), or the current clip's with none.
void sessionToClipView(std::optional<deluge::project::ClipAddress> clip);
/// @brief The master compressor's gain-reduction meter on the upper mod LEDs while its knobs are being edited, a
///        fifth of the graphics routines (`potentiallyUpdateCompressorLEDs`): the session's and the views over it.
void updateCompressorLeds();
/// @brief The session's way to the arranger (`goToArrangementEditor`): the clip view's zoom and scroll kept for the way
///        back, the arranger the root.
void sessionToArranger();
/// @brief The session's way to the arranger with @p output's instance just placed (`insert_into_arrangement`) held as
///        the arranger's pressed instance at its column @p x, row @p y, ready to be dragged.
void sessionToArrangerHolding(::Output& output, const deluge::ui::scenes::bind::ArrangementPlacement& placed, uint8_t x,
                              uint8_t y);
/// @name The arranger's switches to the other roots, performed now as `root_views()` performs them after a tick
/// @{
/// @brief The arranger's SESSION arm (`goToSongView`): the clip view's zoom and scroll put back, the session the root.
void arranger_to_session();
/// @brief The arranger's SESSION arm with an instance held, its clip moved to the session (`moveClipToSession`): the
///        session the root, the rows layout holding @p clip by the pad (@p x, @p y) on the row it shows on, its release
///        doing nothing more; the gold knobs on @p clip.
void arranger_to_session_holding(project::ClipAddress clip, uint8_t x, uint8_t y);
/// @brief Into @p clip's view from the arranger's instance at pad (@p x, @p y), which starts at @p instance_start: the
///        clip current, the explode (or an audio clip's expand) begun from that pad.
void arranger_into_clip(project::ClipAddress clip, uint8_t x, uint8_t y, int32_t instance_start);
/// @brief The arranger's CLIP arm: the automation view on the arrangement, as `to_automation({.from =
///        AutomationEntry::From::ARRANGEMENT})` opens it.
void open_automation_from_arranger();
/// @brief A root's KEYBOARD arm: the performance view, opened by KEYBOARD (`performanceViewOpenedByKeyboard`).
void open_performance_from_keyboard();
/// @brief The rename scene on @p track's name, over the view, in the guest (open already, or opened for it); nothing
///        for a track the song does not hold.
void open_track_name_scene(project::TrackId track);
/// @}

/// @brief Open the view or UI a root scene's press asked for during the shell's tick (SESSION, CLIP, SELECT, SAVE,
///        LOAD), now that the tick has drawn and sent its frame: opened inside it, the new root or UI would be drawn
///        over, and a menu opening would empty the input the tick is still reading.
void dispatchRootViewOpens();
/// @brief Drop an open a root scene asked for and the tick has not dispatched: the UIs are taken down for another
///        song, whose clip ids the open's clip would name.
void forgetRootViewOpens();

/// @brief The host's SessionMacros: the current song's eight macros, run as `View::activateMacro` runs them.
[[nodiscard]] deluge::ui::scenes::bind::SessionMacros& session_macros();
/// @brief The session clip of @p output an output-cycle macro launches: the first after its first active one, round to
///        the first; the first when none is active; none when the output has no other session clip.
[[nodiscard]] ::Clip* next_session_clip_for(const ::Output* output);
/// @brief Session macro @p y's pad as a macros column draws it with no slot selected (main's `View::renderMacros`).
/// @param y    The macro's slot, one per row.
/// @param held Whether its pad is down.
/// @return The pad's colour.
[[nodiscard]] RGB session_macro_pad(uint8_t y, bool held);
/// @brief The keyboard's note-play port (`shell_host/clip_notes.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipNotes& clip_notes();
/// @brief The clip-screen edits (`shell_host/clip_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipEdits& clip_edits();
/// @brief Send the kit-row functions below to @p edits instead of `clip_edits()`, for specs, which record what the
///        clip view's gestures ask. Nothing outside a spec calls this.
/// @param edits The edits, or null to put the host's back.
void route_clip_edits(deluge::ui::scenes::bind::ClipEdits* edits);
/// @brief A turn of the clip views' held quantize gesture, through `clip_edits()` (`ClipEdits::quantize`).
/// @return The rows whose notes the turn changed.
std::vector<project::NoteRowAddress> quantize(project::ClipAddress clip,
                                              std::optional<std::span<const project::NoteRowAddress>> rows,
                                              int8_t amount, uint32_t square_ticks);
/// @brief The clip view's screen transpose (X held with a vertical turn), through `clip_edits()`
///        (`ClipEdits::transpose_screen`).
/// @return Whether any note moved.
bool transpose_screen(project::ClipAddress clip, int32_t start, int32_t end, int8_t offset, bool in_octave);
/// @name The clip view's kit-row gestures, through `clip_edits()`
/// @{
bool create_drum(project::NoteRowAddress row, project::DrumType type);
std::optional<project::NoteRowAddress> create_drum_row(project::ClipAddress clip,
                                                       deluge::ui::scenes::bind::KitRowEnd end, project::DrumType type);
bool delete_kit_row(project::NoteRowAddress row);
bool delete_unused_kit_rows(project::ClipAddress clip);
bool move_kit_row(project::NoteRowAddress row, int32_t rows);
bool reorder_kit_row(project::NoteRowAddress row, project::NoteRowAddress onto);
std::optional<project::KitRowId> flip_drum(project::NoteRowAddress row, int8_t offset);
void remove_drum(project::ClipAddress clip, project::KitRowId drum);
/// @}
/// @brief The drum a flip of @p offset (forward when >= 0) from @p from (null: no drum) lands on in @p kit: the next
///        (or previous) of the kit's drums, in its rows' order and with no drum between its last and its first, that
///        is no drum or one no row of @p clip plays; @p from itself when there is none.
[[nodiscard]] ::Drum* next_unused_drum(::Kit& kit, ::InstrumentClip& clip, ::Drum* from, int8_t offset);
/// @brief The keyboard's sidebar columns' actions (`shell_host/keyboard_columns.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::KeyboardColumns& keyboard_columns();
/// @brief A clip screen's arm bodies (`shell_host/clip_screen.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipScreen& clip_screen();
/// @brief The instrument clip root's main pad rows @p main_rows and sidebar rows @p side_rows (a bit each) asked to
///        draw again at once, as `main` asks; nothing while the root is not open (`shell_host/clip_screen.cpp`).
void redraw_clip_grid(uint32_t main_rows = 0xFFFFFFFF, uint32_t side_rows = 0xFFFFFFFF);
/// @brief The session's clip menus' actions (`shell_host/session_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::SessionMenus& session_menus();
/// @brief A note's and a row's own params (`shell_host/note_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::NoteEdits& note_edits();
/// @brief Change @p change's param on the notes @p notes reach: the automation view's held-note turns and the fill
///        button, through `note_edits()`.
void change_notes(std::span<const project::NoteSpan> notes, project::NoteParamChange change);
/// @brief Change @p change's param on @p row: both clip views' held-audition turns and the fill button. Unlike the
///        menu's write through `note_edits()`, it repaints nothing.
void change_row(project::RowAddress row, project::RowParamChange change);
/// @brief Several notes of other velocities: no one value to show, only which way a turn moved them.
struct MixedVelocities {
	bool operator==(const MixedVelocities&) const = default;
};
/// @brief What a velocity turn shows: none before it has seen a note, the one velocity its notes share, or mixed.
using ShownVelocity = std::optional<std::variant<uint8_t, MixedVelocities>>;
/// @return @p shown once the turn has also seen a note of @p velocity: that velocity when it had seen none, the same
///         when equal, else mixed.
[[nodiscard]] ShownVelocity shown_velocity(ShownVelocity shown, uint8_t velocity);
/// @brief The clip view's note popup: a held note's or audition's name, or a note turn's readout, the popup a later
///        detent and the auditions' end ask about. @p token is the one just raised; 0 leaves the last one standing.
void own_note_popup(deluge::base::notify::PopupToken token);
/// @brief Whether the clip view's note popup is still up: nothing else took the slot since it was raised.
[[nodiscard]] bool note_popup_up();
/// @brief The `PopupType` value of the clip view's note popup while it is up, else nothing.
[[nodiscard]] std::optional<uint8_t> note_popup_type();
/// @brief A velocity turn's readout: the value @p shown, or for mixed velocities which way @p change moved them;
///        nothing when it saw no note, and no value under the automation view, whose velocity editor draws it.
void show_velocity(ShownVelocity shown, int32_t change);
/// @brief Set notes of @p row to velocities outright (the automation view's velocity pads and ramps), as one undo step
///        that a held turn's other note edits on the row join.
/// @return Whether they were set.
bool set_note_velocities(project::NoteRowAddress row, std::vector<deluge::edits::SetNoteVelocities::Entry>&& entries);
/// @brief The param a Select turn over held notes or a held audition edits, as both clip views take it: the one whose
///        popup is up, else probability for a turn down and iterance for a turn up; none for no turn with neither up.
[[nodiscard]] std::optional<project::NoteParam> probability_or_iterance_turn(int32_t offset);
/// @brief `probability_or_iterance_turn` for a held audition: the row's probability or iterance.
[[nodiscard]] std::optional<project::RowParam> probability_or_iterance_row_turn(int32_t offset);
/// @brief The held-audition row edits (`shell_host/note_row_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::NoteRowEdits& note_row_edits();
/// @brief @p row's colour offset moved by @p offset, wrapping within the 72 colours, as `main` moves it (no undo step);
///        `Dirty::RowColours` raised (`shell_host/note_row_edits.cpp`).
/// @return The pad row the moved row shows on, which may lie off screen; none for a row the current clip does not
///         hold, which is left alone.
std::optional<int32_t> shift_row_colour(project::RowAddress row, int32_t offset);
/// @name The automation view's held-audition row edits, through `note_row_edits()`
/// @{
void change_note_row_length(project::RowAddress row, int32_t offset);
void rotate_note_row(project::RowAddress row, int32_t offset);
void change_euclidean_events(project::RowAddress row, int32_t offset);
void change_note_repeat(project::RowAddress row, int32_t offset);
/// @return The row made at @p at, or the one there; none when refused.
std::optional<project::NoteRowAddress> create_note_row(project::PitchRow at);
/// @brief The row @p row names on the current clip, a melodic pitch's made first when @p create asks (as a press on
///        the pitch makes it).
/// @return The row; none for another clip's row, a row that is gone, a kit's pitch, a pitch with no row and no
///         @p create, or a row refused.
[[nodiscard]] std::optional<deluge::bridge::RowTarget> row_for_edit(const project::RowAddress& row, bool create);
/// @brief The selection after a row was made at @p at: a selection that named the pitch names @p made; otherwise the
///        selected pad row is resolved again, as its pitch may now have its row.
void follow_made_row(project::PitchRow at, project::NoteRowId made);
void press_row_mute_pad(project::RowAddress row);
void scroll_note_rows(project::ClipAddress clip, int32_t rows);
/// @}
/// @return Ticks from square @p square's start to the next square's, held within @p effective_length, at the clip
///         screen's zoom and scroll.
[[nodiscard]] int32_t square_width(int32_t square, int32_t effective_length);
/// @brief Note placement (`shell_host/note_writes.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::NoteWrites& note_writes();
/// @name The clip grid's edit pads, through `note_writes.cpp`'s bodies
/// @{
/// @brief What a press found on its square, or made there.
enum class SquarePress : uint8_t {
	PLACED,   ///< a note placed on the empty square (a tail reaching in cut there, on a row with no tails)
	HEAD,     ///< one note starts in the square
	BLURRED,  ///< several notes start in the square
	TAIL,     ///< a note's tail reaches into the square
	EXTENDED, ///< the note before the empty square lengthened through it (X held, on a row with tails)
};
/// @brief A press on the square [@p start, @p start + @p width) of @p row, in the press session's NOTE_EDIT step,
///        which every press opens or joins (a press that writes nothing included). With @p loop_length, a sample's
///        note on an empty row, the row's own length (or, with none, the clip's) becomes it first. Then a note
///        @p length long is placed on an empty square; with @p extend_previous, on a row with tails, the note before
///        an empty square is lengthened through it instead.
/// @return What the square holds; none when the place found no room (an error to show).
[[nodiscard]] std::optional<SquarePress> press_square(project::NoteRowAddress row, int32_t start, int32_t width,
                                                      int32_t length, bool extend_previous,
                                                      std::optional<int32_t> loop_length);
/// @brief A second press to the right of a held press on @p row, on the square [@p square_start, @p square_start +
///        @p square_width), in the hold's NOTE_EDIT step, opened or joined though nothing changes. The held note (at
///        @p pos, @p length long; a blurred press's: the last note starting before the square's end) is taken up to
///        the square's start, or through the square when it did not reach it; lengthening stops at the row's next
///        note. The note at @p pos takes the length when it is there.
/// @return The held note's length after; none for a blurred press with no note before the square's end.
[[nodiscard]] std::optional<int32_t> press_tail(project::NoteRowAddress row, bool blurred, int32_t pos, int32_t length,
                                                int32_t square_start, int32_t square_width);
/// @brief The held notes, each held press's, nudged by @p offset ticks (clamped to ±1) in the NOTE_NUDGE step, the
///        presses carried as `NoteWrites::nudge` carries them; an @p offset of 0 marks them turned and moves nothing.
/// @return Whether a note moved; the error that stopped the nudge, which the caller shows.
[[nodiscard]] std::expected<bool, Error> nudge_held_notes(int32_t offset);
/// @}
/// @name The squares under the held edit pads, as the clip screen last read them (`shell_host/note_edits.cpp`)
/// @{
/// @brief The square under a held press.
struct PressSquare {
	std::optional<uint8_t> velocity{}; ///< its notes' mean velocity; none for a square not read or with no notes
	bool has_note = false;             ///< a note starts in it
	bool operator==(const PressSquare&) const = default;
};
/// @brief Each press on pad row @p y reads the square it holds on @p row, @p length ticks long.
void read_press_squares(::NoteRow& row, int32_t length, uint8_t y);
/// @return The square the press in @p slot holds, as last read.
[[nodiscard]] PressSquare press_square(uint8_t slot);
/// @brief The press in @p slot begins or ends: its square is unread.
void forget_press_square(uint8_t slot);
/// @brief The edit press in @p slot let go, its square and its note's kept expression forgotten.
void end_edit_press(uint8_t slot);
/// @brief Every empty slot's square and kept expression forgotten: the presses a scene let go of itself.
void forget_ended_presses();
/// @brief Once no edit press is held: the notes-pressed mode left, the knobs back on the clip, the NOTE_EDIT step
///        closed.
void close_edit_presses_if_none();
/// @}

/// @name The held notes riding the clip view's scroll, through `note_writes.cpp`'s one body
/// @{
/// @brief The ride's start, before the scroll: a press on a blurred square, or whose row is gone, let go; the others
///        off any accidental; the NOTE_EDIT step opened or joined, which keeps the scroll before.
void begin_held_notes_ride();
/// @brief Drop the MPE a held press's ride kept for its note while no row would take it: the press in @p slot begins
///        or ends.
void forget_held_note_expression(uint8_t slot);
/// @brief The ride's end, after the scroll: the held notes moved as one `MoveNotes` to the rows now under their pads,
///        the presses carried with them, the step keeping the scroll after.
void end_held_notes_ride(project::ClipAddress clip);
/// @brief @p scroll, the clip view's scroll of @p clip's rows, with the held notes riding it.
// TODO(c++26): take std::function_ref<void()> once the device's libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1
// does not).
template <typename Scroll>
void ride_held_notes(project::ClipAddress clip, Scroll&& scroll) {
	begin_held_notes_ride();
	std::forward<Scroll>(scroll)();
	end_held_notes_ride(clip);
}
/// @}
/// @brief The clip screen's commands beyond the clip edits (`shell_host/clip_commands.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipCommands& clip_commands();
/// @return The drum creator, for the current kit clip.
[[nodiscard]] deluge::ui::scenes::bind::DrumCreator& drum_creator();
/// @brief The drum creator opened on a new sample drum for @p row of the current kit clip, the drum selected: the
///        sample browser, or for @p record the recorder. A creator that refuses to open says so, and the drum stays
///        as an ordinary empty drum (`shell_host/drum_creator.cpp`).
/// @return Whether the drum was made; an error made none, and says so.
bool enter_drum_creator(project::NoteRowAddress row, bool record);
/// @brief The current kit clip's row at pad row @p y if it plays no drum, else a new row at that end of its rows
///        (below the rows for @p y under them), the selection kept on its row (`shell_host/drum_creator.cpp`).
/// @return The row; none when no row could be had.
[[nodiscard]] std::optional<project::NoteRowAddress> empty_kit_row(int32_t y);
/// @brief Send the functions below to @p commands instead of `clip_commands()`, for specs, which record what the
///        automation view asks. Nothing outside a spec calls this.
/// @param commands The commands, or null to put the host's back.
void route_clip_commands(deluge::ui::scenes::bind::ClipCommands* commands);
/// @name The automation view's clip-screen commands, through `clip_commands()`
/// @{
bool transpose_clip_key(project::ClipAddress clip, int32_t offset);
bool save_kit_row(project::NoteRowAddress row);
void learn_mute_pad(project::RowAddress row, bool on);
void learn_audition_pad(project::RowAddress row, bool on);
bool stop_quantize(project::ClipAddress clip);
bool double_clip_length(project::ClipAddress clip);
/// @}
/// @brief The edit pad held in @p slot is the newest press: the MPE played while it is held starts its readings afresh
///        (`shell_host/mpe_capture.cpp`).
void mpe_capture_begin(uint8_t slot);
/// @brief A track's type, preset and colour (`shell_host/track_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::TrackEdits& track_edits();
/// @name The arranger's held-row arms, through `track_edits()`' track members
/// @{
/// @brief A new synth track at @p place in the song's order, its preset acquired first.
std::expected<void, deluge::ui::scenes::bind::EditRefusal> create_track(int32_t place);
std::expected<void, deluge::ui::scenes::bind::EditRefusal> change_track_type(project::TrackId track,
                                                                             project::TrackKind kind);
void open_track_preset_browser(project::TrackId track, project::TrackKind kind);
void step_track_preset(project::TrackId track, int8_t offset);
std::expected<void, deluge::ui::scenes::bind::EditRefusal> convert_track_to_audio(project::TrackId track);
bool move_track(project::TrackId track, int8_t direction);
std::expected<void, deluge::ui::scenes::bind::EditRefusal> delete_track(project::TrackId track);
/// @}
/// @name The preset acquirer's completions of the track members, each once its preset has landed
/// @{
/// @brief `create_track`'s synth taken into the song at the request's place. The press the arranger's pad made goes
///        on to audition it there; with none, nothing is pointed at it.
void complete_new_track(const storage::PresetRequest& request, const storage::AcquireResult& acquired);
/// @brief `change_track_type`'s synth or kit put in place of the request's old instrument.
void complete_track_type(const storage::PresetRequest& request, const storage::AcquireResult& acquired);
/// @brief `step_track_preset`'s next preset put in place of the request's old instrument.
void complete_track_preset(const storage::PresetRequest& request, const storage::AcquireResult& acquired);
/// @}
/// @brief The session's clip edits (`shell_host/session_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::SessionEdits& session_edits();
/// @brief The song's affect-entire flipped, the knobs on the song (`SessionEdits::toggle_affect_entire`).
void toggle_affect_entire();
/// @brief The session's launch actions (`shell_host/launch_actions.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::LaunchActions& launch_actions();
/// @name The arranger's status-pad arms, through `launch_actions()`' track members
/// @{
/// @brief @p track's arrangement mute toggled (a soloing track unsoloed instead).
/// @return Whether every status pad redraws: the song's soloing ended.
bool mute_track_in_arrangement(project::TrackId track);
/// @brief @p track's arrangement solo toggled.
/// @return Whether every status pad redraws: the song's soloing began or ended.
bool solo_track_in_arrangement(project::TrackId track);
/// @brief @p track's record arm toggled.
void arm_track(project::TrackId track);
/// @}
/// @brief A track's audition from its arrangement row (`shell_host/track_audition.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::TrackAudition& track_audition();
/// @name The arranger's audition pad, through `track_audition()`
/// @{
void begin_track_audition(project::TrackId track);
void end_track_audition(project::TrackId track);
/// @brief @p track's audition note ended even while the song plays: the playback has begun under a held audition pad.
void end_track_audition_even_while_playing(project::TrackId track);
void point_knobs_at_track(project::TrackId track);
/// @}
/// @brief The arrangement's tracks, instances and navigation (`shell_host/arrangement_rows.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::ArrangementRows& arrangement_rows();
/// @brief The arrangement's navigation and follow mode, written (`shell_host/arrangement_scroll.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ArrangementScroll& arrangement_scroll();
/// @brief The arrangement's instance edits and time shifts, by track and instance id
///        (`shell_host/arrangement_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ArrangementEdits& arrangement_edits();
/// @name The arrangement's navigation and follow mode as legacy writes them, through `arrangement_scroll()`
/// @{
/// @brief The arrangement scrolled to @p x_scroll ticks, zoomed to @p x_zoom ticks a column and scrolled vertically to
///        @p y_scroll.
void set_arrangement_navigation(int32_t x_scroll, uint32_t x_zoom, int32_t y_scroll);
/// @brief The arrangement's follow mode set to @p on, its LED lit to match; on, the screen follows the cursor now
///        when the cursor is on it, off, it stops following.
void set_arrangement_follow_mode(bool on);
/// @}
/// @brief The automation view's reads by address (`shell_host/automation_facts.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::AutomationFacts& automation_facts();
/// @brief The automation view's param selection, through the menu glue's (`shell_host/automation_facts.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::AutomationSelection& automation_selection();
/// @brief The automation editor's lane edits, and its own clipboard (`shell_host/automation_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::AutomationEdits& automation_edits();
/// @brief The automation editor's clipboard emptied, as at boot.
void forget_automation_clipboard();
/// @brief The automation view's arrangement frame, through the arranger's frame routine, and the auditioned track's
///        screen (`shell_host/automation_facts.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::AutomationArrangement& automation_arrangement();
/// @brief What an instrument clip's rows show on the main pads (`shell_host/clip_rows.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::ClipRowFacts& clip_row_facts();
/// @brief The velocity editor's reads of a row's squares (`shell_host/velocity_edits.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::VelocityFacts& velocity_facts();
/// @brief The velocity editor's sets, scales and ramps, in the hold's `NOTE_EDIT` step
/// (`shell_host/velocity_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::VelocityEdits& velocity_edits();
/// @brief The model and the sound around a clip screen's held pads (`shell_host/velocity_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::NoteHolds& note_holds();
/// @brief The output @p track names in the current song, or null.
[[nodiscard]] ::Output* output_for(project::TrackId track);
/// @brief @p output's name as its held row's screen shows it: its own, else a MIDI track's channel (or "Lower",
///        "Upper", "Transpose"), a CV track's ("1 and 2" for both), else empty.
[[nodiscard]] std::string output_display_name(::Output& output);
/// @brief What tells @p output apart from the other tracks of its kind: a MIDI or CV track's channel, an audio
///        track's mode; none for a synth or a kit.
[[nodiscard]] project::TrackKindDetail output_kind_detail(const ::Output& output);
/// @brief The session view's reads (`shell_host/session_facts.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::SessionFacts& session_facts();
/// @brief The keyboard's reads (`shell_host/keyboard_facts.cpp`).
[[nodiscard]] const deluge::ui::scenes::bind::KeyboardFacts& keyboard_facts();
/// @brief The colour @p clip draws @p note (a pitch, or a kit row's index) in on the keyboard.
[[nodiscard]] RGB keyboard_note_colour(InstrumentClip& clip, int32_t note);
/// @brief Where the recording playhead is on the keyboard's top row while @p clip records.
[[nodiscard]] deluge::ui::scenes::bind::TickSquare keyboard_tick_square(::Clip& clip);
/// @brief Light @p note as incoming MIDI does (its velocity, 0 for off), or a norns grid note; each bumps the
///        keyboard's highlights generation and redraws it.
void highlight_incoming_note(int32_t note, uint8_t value);
void light_norns_note(int32_t note, uint8_t value);
/// @brief The keyboard's highlight arrays, for the legacy layouts that draw them.
[[nodiscard]] std::span<uint8_t, 144> incoming_note_highlights();
[[nodiscard]] std::span<uint8_t, 144> norns_note_highlights();
/// @brief The performance scene's song params (`shell_host/performance_params.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::PerformanceParams& performance_params();
/// @brief The performance view's layout file (`shell_host/performance_layouts.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::PerformanceLayouts& performance_layouts();
/// @brief Forget the layout file's read, as a boot has not made it: the next request reads the card again (the
///        settings channel's scenario reads it a second time through its real entry point).
void forgetPerformanceLayoutRead();
/// @brief The session or arranger under the performance view (`shell_host/performance_root.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::PerformanceRoot& performance_root();
/// @brief Apply the transition the performance view asked for this turn, after the scene's turn.
void dispatchPerformanceRootOpens();
/// @brief The performance view's graphics routine: the session's or arranger's per-frame cues beneath it.
void performanceRootGraphicsRoutine();

/// @brief The layout file's bytes read into columns; none when they are not a layout file.
[[nodiscard]] std::optional<deluge::ui::scenes::bind::PerformanceLayout>
performance_layout_from_xml(std::span<uint8_t> bytes);
/// @brief The layout file's bytes for @p layout, its document head included.
[[nodiscard]] std::string performance_layout_to_xml(const deluge::ui::scenes::bind::PerformanceLayout& layout);

/// @brief Give the overlays, the slicer and the audio clip scene the app's ports they read. Idempotent; the boot and
///        every guest open call it.
void install_scene_ports();

/// @brief The host's WriteSink and controls::Sink: the menus' writes and the knobs', applied to the current song as
///        Edits.
///
/// A sound target's request becomes SetEngineSetting on the sound's slot, and its partner row's value a second one;
/// with affect-entire held on a kit, one SetKitSetting over the kit's sound drums the target's fan-out rule picks,
/// read in each drum's own context, as legacy's loop picks them (and its partner a second); a drum that refuses the
/// value is left as it was, as legacy's loop writes it harmlessly. A sample's loop mode set to play once ends the kit
/// arpeggiator's note first. An effect target's request is the same on a sound's slot, and on a host chain (the whole
/// kit's, an audio track's, the master's) SetEffectSetting on the chain, its partner second. A request whose slot or
/// chain does not resolve, or a sound with no slot, is refused: logged and counted, never applied through the
/// runtime's setter alone.
class HostEditSink final : public deluge::ui::scenes::bind::WriteSink, public deluge::ui::controls::Sink {
public:
	bool write(const deluge::ui::scenes::bind::WriteRequest& request) override;
	bool delete_automation(const project::ParamAddress& address) override;
	bool reset_param_values(const project::OwnerKey& set) override;
	bool write_text(const deluge::ui::scenes::bind::Target& target, const deluge::ui::scenes::bind::Addresses& where,
	                std::string_view text) override;
	void set_default_audio_input_channel(int32_t channel) override;
	void set_song_threshold_recording(int32_t mode) override;
	void set_reverb_sidechain_sync_type(plugin::SyncType type) override;

	bool write_param(const project::ParamAddress& address, int32_t value, int32_t pos, int32_t length,
	                 deluge::ui::controls::Resolution resolution) override;
	void learned_written(const project::ParamAddress& address, int32_t knob_pos) override;
	std::optional<uint32_t> take_for(uint32_t output_id) override;
	bool make_param(const project::ParamAddress& address) override;
	void knob_absolute(const project::OwnerParamTarget& target, const project::MidiCommand& source) override;
	bool knob_mode(project::KnobModeOwner owner, uint8_t mode) override;
	bool chain_view(project::ChainAddress chain, std::string_view key, std::string_view word) override;
	bool write_controls(project::ControlsAddress owner, std::vector<project::ControllerMapping> controls) override;
	bool stutter(const deluge::ui::controls::KnobFocus& focus, bool begin) override;
	bool grab_region(const deluge::ui::controls::KnobFocus& focus, uint32_t pos) override;
	bool write_effect(const deluge::ui::scenes::bind::EffectOwner& owner, std::string_view path,
	                  const serialization::Value& value) override;
	bool midi_cc_select(const deluge::ui::controls::KnobFocus& focus, int32_t knob, bool on) override;
	bool delete_knob_automation(const project::ParamAddress& address) override;
	bool instrument_edited(const deluge::ui::controls::KnobFocus& focus) override;

	/// @brief How many writes this sink has refused since start-up.
	/// @return The count: a request whose slot does not resolve, a sound with no slot, or a value its Edit refused.
	[[nodiscard]] uint32_t refusals() const { return refusals_; }

private:
	/// @brief Apply @p request, counting a refusal.
	void apply(const deluge::ui::scenes::bind::WriteRequest& request);
	/// @brief A PARAM target's write: SetParamValue by its address, or SetKitParamValue under affect-entire on a kit
	///        row; then MIDI follow's feedback.
	void write_param_target(const deluge::ui::scenes::bind::WriteRequest& request);
	/// @brief A CABLE target's write: SetPatchCable by its address, or, polarity only, SetCablePolarity.
	void write_cable_target(const deluge::ui::scenes::bind::WriteRequest& request);
	/// @brief Apply @p edit to the current song, counting a refusal.
	/// @return Whether it applied.
	bool counted_apply(edits::Edit& edit);

	uint32_t refusals_{0}; ///< the writes refused since start-up
};

/// @brief The host's HostEditSink: both `Ports::writes` and `Ports::controls_sink`.
[[nodiscard]] HostEditSink& edit_sink();

/// @brief How many menu writes the host's edit sink has refused since start-up. Each is also logged.
/// @return HostEditSink::refusals of @ref edit_sink.
[[nodiscard]] uint32_t edit_refusals();

/// @brief Apply @p edit to the current song: the one way the write ports apply an Edit.
/// @param edit The edit. The caller has checked that a song is loaded.
/// @return Whether the edit applied (`Error::NONE`).
[[nodiscard]] bool applied(edits::Edit& edit);
/// @brief Applies @p edit to the current song in the step @p opening opens or joins.
/// @return Whether it applied.
[[nodiscard]] bool applied(edits::ReversibleEdit& edit, edits::StepOpening opening);

/// @brief The audio clip @p clip addresses in the current song, or null: shared by the clip port and the waveforms.
[[nodiscard]] ::AudioClip* audio_clip_at(project::ClipAddress clip);

} // namespace deluge::gui::shell_host
