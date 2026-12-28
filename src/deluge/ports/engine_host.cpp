#include "ports/engine_host.h"
#include "gui/ui/shell_root_view.h"
#include "ports/board.h"
#include "ports/view.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/session/session_scene.h"

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "board_config.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/saved_view.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui/undo_navigation.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/session_root.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/output.h"
#include "model/session/output_swaps.h"
#include "model/song/song.h"
#include "playback/mode/launch_command.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "ports/host_lister.h"
#include "ports/indicators.h"
#include "ports/knob_focus.h"
#include "ports/note_clipboard.h"
#include "ports/note_edit_seam.h"
#include "ports/track_edits.h"
#include "processing/stem_export/stem_export.h"
#include "project/instrument_slot.h"
#include "project/topology/ids.h"
#include "storage/deserializer.h"
#include "storage/load/instrument_load.h"
#include "storage/load/pattern_io.h"
#include "storage/load/preset_follow_ups.h"
#include "storage/load/randomize_drums.h"
#include "storage/load/song_loader.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clipboard_notices.h"
#include "ui/scenes/services/output_type_leds.h"
#include "ui/scenes/services/song_readouts.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "util/functions.h"
#include <etl/string.h>

import std.compat;

extern void setUIForLoadedSong(Song* song);
extern void setUIForNewSong(Song* song);
extern void setupBlankSong();

namespace deluge::ports {
namespace {

/// The working animation's raise count once the next-song listing raised it: the listing's end takes the animation
/// down only if no other feature has raised it since.
PLACE_SDRAM_BSS uint32_t g_list_animation;

/// @return The lister the next-song listing walks with: it gives the channel to every other lister. The listers are
///         cold, so they live in SDRAM.
HostLister& nextSongLister() {
	PLACE_SDRAM_DATA static HostLister lister{HostLister::Role::Yielding};
	return lister;
}

/// @brief What the song load reads of the buttons while its swap waits.
class ButtonSwapHost final : public storage::load::SongSwapHost {
public:
	[[nodiscard]] bool load_held() const override {
		return deluge::ports::board::held(deluge::ui::shell::ButtonId::Load);
	}
	[[nodiscard]] bool tempo_held() const override {
		return deluge::ports::board::held(deluge::ui::shell::ButtonId::TempoEnc);
	}
};

/// Whether a load holds the UI (`load_gate_closed`).
PLACE_SDRAM_BSS bool g_load_gate_closed;

void onGateChanged(const base::notify::GateOutcome& gate) {
	using base::notify::GateOwner;
	switch (gate.owner) {
	case GateOwner::SongLoad:
	case GateOwner::ClearSong:
		g_load_gate_closed = gate.closed;
		return;
	case GateOwner::InstrumentLoad:
	case GateOwner::FolderImport:
	case GateOwner::SampleClaim:
	case GateOwner::RandomizeDrums:
		// Clear-song and song-load hold the same gate: a load's or an import's opening never releases the song load's
		// while its swap is under way.
		if (gate.closed) {
			g_load_gate_closed = true;
		}
		else if (!storage::load::songLoader.arm_engaged()) {
			g_load_gate_closed = false;
		}
		return;
	default:
		return;
	}
}

/// @return The walks' lister: refused while the browsers' lister has a job out.
HostLister& walkLister() {
	PLACE_SDRAM_DATA static HostLister lister{HostLister::Role::Walk};
	return lister;
}

void onFollowUp(const base::notify::FollowUpOutcome& follow) {
	using base::notify::FollowUp;
	switch (follow.what) {
	case FollowUp::EndHeldPresses:
		deluge::gui::ui::shellRuntime().releaseHeldPads();
		matrixDriver.noteNoPresses();
		return;
	case FollowUp::ReleaseUis:
		nullifyUIs();
		return;
	case FollowUp::UiForNewSong:
		setUIForNewSong(currentSong);
		return;
	case FollowUp::MinderLeds:
		instrumentClipMinder().InstrumentClipMinder::setLedStates();
		return;
	case FollowUp::ClipRootRedraw:
		// The instrument clip screen's whole redraw.
		base::notify::raise(base::notify::Dirty::GridMain);
		base::notify::raise(base::notify::Dirty::GridSidebar);
		base::notify::raise(base::notify::Dirty::Oled);
		gui::ui::ShellRuntime::armTickSoon();
		return;
	case FollowUp::KeyboardLayout:
		// The layout is the current clip's: only while the gesture's clip is still current.
		if (getCurrentInstrumentClip() != nullptr && getCurrentInstrumentClip()->id() == follow.id) {
			keyboardLayoutRefresh();
		}
		return;
	case FollowUp::KeyboardInstrument:
		if (currentSong != nullptr && follow.id != base::notify::kNoId) {
			if (Output* const output = currentSong->outputForId(follow.id); output != nullptr) {
				keyboardInstrumentChanged(static_cast<Instrument*>(output));
			}
		}
		return;
	case FollowUp::SessionRows:
		sessionRequestRendering();
		return;
	case FollowUp::RowColoursIfClipRoot:
		if (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kInstrumentClip)
		    || deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation)) {
			base::notify::raise(base::notify::Dirty::RowColours);
			rootNeedsRendering();
		}
		return;
	case FollowUp::ClearWorkingNow:
		display->removeWorkingAnimation();
		return;
	case FollowUp::ClearLoadingNow:
		display->removeLoadingAnimation();
		return;
	case FollowUp::ArmTickSoon:
		gui::ui::ShellRuntime::armTickSoon();
		return;
	case FollowUp::OutputChangedUnderRoot:
		// Under a browser the screen is the browser's.
		if (!deluge::ports::view::root_takes_input()) {
			base::notify::raise(base::notify::Dirty::OutputChanged);
		}
		return;
	case FollowUp::PadsIfClipRoot:
		if (root_shows_audition_pads()) {
			renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
		}
		return;
	case FollowUp::KnobsOnSong:
		focus_knobs_on(currentSong);
		return;
	case FollowUp::EndKnobsStutter:
		// Only a stutter the knobs hold ends.
		if (deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)) {
			end_knobs_stutter();
		}
		return;
	case FollowUp::ArrangementPlaybackBegan:
		// The id carries the scroll playback began at, which the arranger's follow measures from.
		arrangerPlaybackStartedWithScroll(static_cast<int32_t>(follow.id));
		return;
	case FollowUp::ArrangerFollowReassess:
		arrangerReassessFollow();
		return;
	case FollowUp::ArrangerFollowReassessAt:
		arrangerReassessFollow(static_cast<int32_t>(follow.id));
		return;
	case FollowUp::ArrangerPressUsed:
		arrangerKeepPressFromActing();
		return;
	case FollowUp::RefreshKnobIndicators:
		gui::ui::root_knobs::refresh_indicators();
		return;
	case FollowUp::RewriteViewLeds:
		rewrite_view_leds();
		return;
	case FollowUp::KnobsOnClip:
		focus_knobs_on(follow.id == base::notify::kNoId || currentSong == nullptr ? nullptr
		                                                                          : currentSong->clipForId(follow.id));
		return;
	default:
		return;
	}
}

/// @brief The preset consumers whose tail is view code, each installed as the acquirer's follow-up for it.
void installPresetFollowUps() {
	using storage::AcquireResult;
	using storage::PresetConsumer;
	using storage::PresetRequest;
	using storage::load::set_follow_up;
	set_follow_up(PresetConsumer::BlankSongPreset, [](const PresetRequest& /*request*/, const AcquireResult& acquired) {
		// The swap replaces the default synth, which the knobs still name if its clip was the one on screen: they move
		// on to the preset that replaced it.
		const std::optional<uint32_t> defaultSynth =
		    currentSong->blankPresetInstrument != nullptr ? currentSong->blankPresetInstrument->id() : std::nullopt;
		const auto* knobs = std::get_if<deluge::ui::controls::SoundFocus>(&knob_focus().owner);
		const bool knobsOnDefault = knobs != nullptr && defaultSynth
		                            && knobs->slot.kind == project::SlotAddress::Kind::OUTPUT
		                            && knobs->slot.id == *defaultSynth;
		if (!currentSong->completeBlankPreset(acquired)) {
			return;
		}
		if (knobsOnDefault) {
			focus_knobs_on(acquired.instrument->getActiveClip());
		}
		// The screen drew the default synth's name before the preset arrived: show the preset's, as a song that
		// starts on it does.
		renderUIsForOled();
	});
	set_follow_up(
	    PresetConsumer::ArrangerNewInstrument,
	    [](const PresetRequest& request, const AcquireResult& acquired) { complete_new_track(request, acquired); });
	set_follow_up(PresetConsumer::ArrangerChangeType, [](const PresetRequest& request, const AcquireResult& acquired) {
		complete_track_type(request, acquired);
	});
	set_follow_up(PresetConsumer::ArrangerNavigate, [](const PresetRequest& request, const AcquireResult& acquired) {
		complete_track_preset(request, acquired);
	});
	set_follow_up(PresetConsumer::MinderNewInstrument, [](const PresetRequest& request, const AcquireResult& acquired) {
		// InstrumentClipMinder::completeNewInstrument() reads only its `clip` parameter and global Song state, never
		// `this`, so the clip screen's minder runs it whichever view hosts the clip.
		instrumentClipMinder().InstrumentClipMinder::completeNewInstrument(request.clip, request.outputType,
		                                                                   request.isDx, acquired);
	});
	set_follow_up(PresetConsumer::ViewNewInstrument, [](const PresetRequest& request, const AcquireResult& acquired) {
		(void)instrumentClipCompleteNewInstrument(request.clip, request.outputType, request.isDx, acquired);
	});
	set_follow_up(
	    PresetConsumer::KeyboardNewInstrument, [](const PresetRequest& request, const AcquireResult& acquired) {
		    // ViewNewInstrument's tail, plus the layout refresh the keyboard needs, only when the instrument
		    // was made. The refresh writes the current clip's layout, so it runs only while request.clip is
		    // still the current one: a clip changed since the dispatch must not take it.
		    // A kit swap hands the current clip to a copy: the clip made is the one to compare.
		    if (InstrumentClip* const made =
			        instrumentClipCompleteNewInstrument(request.clip, request.outputType, request.isDx, acquired);
			    made != nullptr && getCurrentInstrumentClip() == made) {
			    keyboardLayoutRefresh();
		    }
	    });
}

/// @brief The root note a song screen last showed, for a transposing MIDI note to compare the song's with.
::deluge::ui::scenes::services::KeyShown keyShown;

/// @return Where @p what shows now: on the screen of the scene on top, or in a popup.
::deluge::ui::scenes::services::ReadoutPlace readoutPlace(::deluge::ui::shell::SongReadout what, bool permanentPopup) {
	return ::deluge::ui::scenes::services::place_of(
	    gui::ui::shellRuntime().shell().stack().input_top(), what,
	    {.root_current = deluge::ports::view::root_takes_input(), .permanent_popup = permanentPopup});
}

/// @brief A tempo was set or asked for: the song's screen draws it as it stands when the scene on top shows it, and a
///        popup under the token the raiser took shows it otherwise.
void showTempo(const base::notify::TempoOutcome& tempo) {
	using ::deluge::ui::scenes::services::ReadoutPlace;
	if (readoutPlace(::deluge::ui::shell::SongReadout::Tempo, hid::display::OLED::isPermanentPopupPresent())
	    == ReadoutPlace::Screen) {
		base::notify::raise(base::notify::Dirty::Oled);
		return;
	}
	etl::string<27> number;
	playbackHandler.getTempoStringForOLED(tempo.bpm, number);
	(void)base::notify::notice_popup_as(tempo.token, ::deluge::ui::scenes::services::tempo_popup_text(number.c_str()),
	                                    static_cast<uint8_t>(PopupType::Tempo));
}

/// @brief The song's key was asked for, or a transposing MIDI note may have moved it: the song's screen draws it as it
///        stands when the scene on top shows it, and a popup shows it otherwise. A transposing note shows a root only
///        on a song screen, and once.
void showKey(const base::notify::ScaleOutcome& key) {
	using ::deluge::ui::scenes::services::ReadoutPlace;
	using ::deluge::ui::shell::SongReadout;
	if (currentSong == nullptr) {
		return;
	}
	if (key.when_changed
	    && (readoutPlace(SongReadout::KeyAndScale, false) != ReadoutPlace::Screen || !keyShown.take(key.root))) {
		return;
	}
	if (readoutPlace(SongReadout::KeyAndScale, hid::display::OLED::isPermanentPopupPresent()) == ReadoutPlace::Screen) {
		base::notify::raise(base::notify::Dirty::Oled);
		return;
	}
	etl::string<40> name;
	currentSong->getCurrentRootNoteAndScaleName(name);
	base::notify::notice_text(std::string_view{name.c_str()});
}

/// @brief A clip began a take (a session clip, or an arrangement recording's): outside a clip view it becomes the
///        current clip, so the knobs, the display and the next tick's readers see the clip that is recording.
void takeBegan(const base::notify::ClipOutcome& take) {
	if (currentSong == nullptr) {
		return;
	}
	if (deluge::ports::view::root().clip_minder) {
		return;
	}
	if (::Clip* const clip = currentSong->clipForId(take.clip); clip != nullptr) {
		currentSong->setCurrentClip(clip);
	}
}

/// @brief A session clip began a take: the song view repaints the clip's row, and a clip screen on the output the
///        user was viewing follows to the new take, which becomes the current clip.
void sessionTakeBegan(const base::notify::SessionTakeOutcome& take) {
	if (currentSong == nullptr) {
		return;
	}
	::Clip* const clip = currentSong->clipForId(take.clip);
	if (clip == nullptr) {
		return;
	}
	if (deluge::ports::view::root_is(deluge::ui::scenes::session::kSessionSceneKind)) {
		clip->notify_content_changed(); // the row's pads draw the take's notes
	}
	else if (take.current_shares_output && deluge::ports::view::clip_screen_current()) {
		currentSong->setCurrentClip(clip);
		gui::ui::shellRootView.focusRegained();
		base::notify::raise(base::notify::Dirty::GridMain);
		base::notify::raise(base::notify::Dirty::GridSidebar);
	}
}

/// @brief The start of a take was undone on the song's current clip: a clip screen keeps it active, as the user is
///        looking at it, and any other view stops it as the undo stops every other take's clip.
void takeUndone(const base::notify::ClipOutcome& take) {
	if (currentSong == nullptr || deluge::ports::view::clip_screen_current()) {
		return;
	}
	using deluge::playback::LaunchCommand;
	session.apply(LaunchCommand{
	    .kind = LaunchCommand::Kind::TOGGLE, .clip = deluge::project::ClipId{take.clip}, .immediate = true});
}

} // namespace

bool load_gate_closed() {
	return g_load_gate_closed;
}

bool load_gate_holds_ui() {
	return g_load_gate_closed && !storage::load::songLoader.arm_engaged();
}

void handleOutcome(const base::notify::Outcome& outcome) {
	using base::notify::OutcomeKind;
	switch (outcome.kind) {
	case OutcomeKind::SongReleasing:
		g_load_gate_closed = true;
		indicator_leds::setLedState(IndicatorLED::LOAD, false);
		indicator_leds::setLedState(IndicatorLED::BACK, false);
		return;
	case OutcomeKind::SongSwapped:
		// Nothing is under the knobs until the new song's UI is up: the panel stops showing the old song's values.
		indicator_leds::clearKnobIndicatorLevels();
		for (auto led : indicator_leds::modLed) {
			indicator_leds::setLedState(led, false);
		}
		return;
	case OutcomeKind::SongLoaded:
		PadLEDs::doGreyoutInstantly(); // faded out by the new song's first render
		setUIForNewSong(currentSong);
		g_load_gate_closed = false;
		return;
	case OutcomeKind::SongFellBack: {
		const auto* fell = base::notify::payload_of<base::notify::FlagOutcome>(outcome);
		if (fell == nullptr) {
			return;
		}
		if (fell->on) {
			setupBlankSong();
		}
		// The old song survived, its UIs taken down: put its root UI back, or nothing would take input again.
		else if (deluge::ports::view::between_songs()) {
			setUIForLoadedSong(currentSong);
		}
		return;
	}
	case OutcomeKind::GateChanged:
		if (const auto* gate = base::notify::payload_of<base::notify::GateOutcome>(outcome)) {
			onGateChanged(*gate);
		}
		return;
	case OutcomeKind::ListBegan:
		base::notify::notice_text("Loading", base::notify::Notice::Kind::Working);
		g_list_animation = hid::display::OLED::workingAnimationRaises();
		return;
	case OutcomeKind::ListEnded:
		if (hid::display::OLED::workingAnimationRaises() == g_list_animation) {
			base::notify::notice_kind(base::notify::Notice::Kind::ClearWorking);
		}
		return;
	case OutcomeKind::OutputTypeBlink: {
		const auto* blink = base::notify::payload_of<base::notify::BlinkOutcome>(outcome);
		if (blink == nullptr) {
			return;
		}
		const ::Clip* const clip = blink->clip == base::notify::kNoId || currentSong == nullptr
		                               ? nullptr
		                               : currentSong->clipForId(blink->clip);
		std::optional<::deluge::ui::scenes::services::OutputTypeClip> shown;
		if (clip != nullptr && clip->type == ClipType::INSTRUMENT) {
			const auto& ic = static_cast<const InstrumentClip&>(*clip);
			shown = ::deluge::ui::scenes::services::OutputTypeClip{.instrument = true,
			                                                       .on_keyboard = ic.onKeyboardScreen,
			                                                       .in_scale_mode = ic.in_scale_mode(),
			                                                       .kit = ic.output->type == OutputType::KIT,
			                                                       .wrap_editing = ic.wrapEditing};
		}
		indicators().show_output_type(::deluge::ui::scenes::services::output_type_leds(
		    trackKindOf(static_cast<OutputType>(blink->output_type)), shown));
		return;
	}
	case OutcomeKind::SyncScalingChanged:
		indicator_leds::indicateAlertOnLed(IndicatorLED::SYNC_SCALING);
		return;
	case OutcomeKind::RecordArmChanged:
		if (const auto* armed = base::notify::payload_of<base::notify::FlagOutcome>(outcome);
		    armed != nullptr && armed->on) {
			indicator_leds::blinkLed(IndicatorLED::RECORD, 255, 1);
		}
		return;
	case OutcomeKind::TempoShown:
		if (const auto* tempo = base::notify::payload_of<base::notify::TempoOutcome>(outcome)) {
			showTempo(*tempo);
		}
		return;
	case OutcomeKind::ScaleShown:
		if (const auto* key = base::notify::payload_of<base::notify::ScaleOutcome>(outcome)) {
			showKey(*key);
		}
		return;
	case OutcomeKind::TakeBegan:
		if (const auto* take = base::notify::payload_of<base::notify::ClipOutcome>(outcome)) {
			takeBegan(*take);
		}
		return;
	case OutcomeKind::SessionTakeBegan:
		if (const auto* take = base::notify::payload_of<base::notify::SessionTakeOutcome>(outcome)) {
			sessionTakeBegan(*take);
		}
		return;
	case OutcomeKind::TakeUndone:
		if (const auto* take = base::notify::payload_of<base::notify::ClipOutcome>(outcome)) {
			takeUndone(*take);
		}
		return;
	case OutcomeKind::ViewFollowUp:
		if (const auto* follow = base::notify::payload_of<base::notify::FollowUpOutcome>(outcome)) {
			onFollowUp(*follow);
		}
		return;
	default:
		return;
	}
}

storage::load::RandomizeRequest randomize_request() {
	InstrumentClip* clip = getCurrentInstrumentClip();
	auto* kit = static_cast<Kit*>(clip->output);
	return storage::load::RandomizeRequest{
	    .kit = kit,
	    .instrumentClip = clip,
	    .randomizeAll = deluge::ports::board::held(deluge::ui::shell::ButtonId::AffectEntire),
	    .auditioning = deluge::ports::view::held(deluge::ui::shell::Gesture::Auditioning),
	    .auditioned = ports::note_edit::auditioned_rows(),
	    .selectedDrum = kit->selected_drum(),
	};
}

ActionResult randomize_drum_samples() {
	// The rows are chosen as the gesture is pressed: the walk spans ticks, and never reads the live state again
	const storage::load::RandomizeRequest request = randomize_request();
	InstrumentClip& clip = *request.instrumentClip;

	// Whether any row the walk would take could be randomized, without the card: none, and the press is an ordinary
	// edit pad press
	bool any = false;
	if (request.randomizeAll) {
		any = std::ranges::any_of(clip.noteRows, [](NoteRow& row) {
			return !row.muted() && !row.hasNoNotes() && storage::load::drum_is_randomizable(row.drum);
		});
	}
	else if (request.auditioning) {
		for (int32_t y = 0; y < kDisplayHeight && !any; y++) {
			NoteRow* row = request.auditioned[y] ? clip.getNoteRowOnScreen(y, currentSong) : nullptr;
			any = row != nullptr && storage::load::drum_is_randomizable(row->drum);
		}
	}
	else {
		any = storage::load::drum_is_randomizable(request.selectedDrum);
	}
	if (!any) {
		return ActionResult::NOT_DEALT_WITH;
	}

	// The walk closes its gate as it starts.
	storage::load::randomizeDrums.request(request);
	return ActionResult::DEALT_WITH;
}

model::output_swaps::SwapContext swap_context() {
	// A record count-in or a running stem export held the UI mode in `main`, which no swap runs under.
	return {.ui_idle = !deluge::gui::ui::engine_mode_active()
	                   && deluge::ports::view::held_within({deluge::ui::shell::Gesture::ClipHeld}),
	        .from_song_view = deluge::ports::view::root_is(deluge::ui::scenes::session::kSessionSceneKind)};
}

bool root_shows_audition_pads() {
	return deluge::ports::view::root().clip_minder;
}

namespace {

/// @brief A pattern read's popup: a preview names the pattern's width and the view's zoom as note lengths when they
///        differ; a paste says the notes were pasted.
void show_pattern_read(const PatternRead& read, bool preview_only) {
	if (read.pasted != ::deluge::ui::scenes::bind::PasteResult::Pasted || !preview_only) {
		::deluge::ui::scenes::services::show_paste(read.pasted, ::deluge::ui::scenes::services::ClipboardWhat::Pattern);
		return;
	}
	const uint32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	const int32_t copied_zoom = read.copied_width / kDisplayWidth;
	if (copied_zoom == static_cast<int32_t>(zoom)) {
		return;
	}
	etl::string<30> from;
	etl::string<30> to;
	currentSong->getNoteLengthName(from, copied_zoom, "-notes", true);
	currentSong->getNoteLengthName(to, zoom, "-notes", true);
	std::string text = std::string{from.data()} + " -> " + to.data();
	text.resize(std::min<size_t>(text.size(), 28));
	(void)base::notify::notice_popup(text, 0, false);
}

} // namespace

void installEngineHost() {
	base::notify::set_outcome_host(&handleOutcome);
	::deluge::gui::ui::installUndoNavigation();
	::deluge::gui::ui::installSavedView();
	static ButtonSwapHost swapHost;
	storage::load::songLoader.setLister(nextSongLister());
	storage::load::songLoader.setSwapHost(swapHost);
	storage::load::instrumentLoad.setLister(walkLister());
	installPresetFollowUps();
	// Hooks fired outside the UI (a device connecting, the device table saved) ask it whether colours follow the clip.
	setColoursFollowClip(&deluge::gui::ui::device_colours_follow_clip);
	// The pattern loader and saver reach the clip the view shows through these.
	storage::load::set_pattern_io({
	    .read =
	        [](Deserializer& reader, bool overwrite, bool no_scaling, bool preview_only, bool selected_drum_only) {
		        const PatternRead read = read_pattern(reader, shown_clip_window(),
				                                      {.overwrite = overwrite,
				                                       .no_scaling = no_scaling,
				                                       .preview_only = preview_only,
				                                       .selected_drum_only = selected_drum_only});
		        show_pattern_read(read, preview_only);
		        return read.error;
	        },
	    .clear = [](bool selected_drum_only) { clear_for_pattern(selected_drum_only); },
	    .write =
	        [](Serializer& writer, bool selected_drum_only) {
		        ::deluge::ui::scenes::services::show_copy(
		            write_pattern(writer, shown_clip_window(), selected_drum_only),
		            ::deluge::ui::scenes::services::ClipboardWhat::Pattern);
	        },
	});
}

} // namespace deluge::ports
