// Services which the production action logger, clips, outputs and sounds reach, and which these tests don't link:
// UI, playback, MIDI and file loading. The few the tests reach answer as the firmware does with no UI shown, no
// playback and nothing to load; every other one fails if called.
#include "CppUTest/TestHarness.h"
#include "dsp/granular/GranularProcessor.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/save/save_song_ui.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/timeline_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_follow.h"
#include "mocks/sound_services.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/fx/stutterer.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/filters/filter_config.h"
#include "model/note/note_row.h"
#include "model/sample/sample_recorder.h"
#include "model/song/song.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param.h"
#include "modulation/sidechain/sidechain.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "util/functions.h"
#include <cstdlib>
#include <source_location>

namespace {
[[noreturn]] void unexpectedService(std::source_location caller = std::source_location::current()) {
	FAIL((SimpleString("Unexpected firmware service in parameter test: ") + caller.function_name()).asCharString());
	std::abort();
}
} // namespace

// The production signatures are kept, so these can't be static or const.
// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const,cppcoreguidelines-avoid-non-const-global-variables)
PlaybackMode* currentPlaybackMode = nullptr;

// The action logger shows an error when an undo fails, then discards the history, which tests check. Anything else
// shown fails the test.
namespace {
class TestDisplay final : public deluge::hid::Display {
public:
	TestDisplay() : Display(deluge::hid::DisplayType::OLED) {}
	size_t getNumBrowserAndMenuLines() override { unexpectedService(); }
	void displayPopup(char const* /*newText*/, int8_t /*numFlashes*/, bool /*alignRight*/, uint8_t /*drawDot*/,
	                  int32_t /*blinkSpeed*/, PopupType /*type*/) override {
		unexpectedService();
	}
	void popupText(char const* /*text*/, PopupType /*type*/) override { unexpectedService(); }
	void popupTextTemporary(char const* /*text*/, PopupType /*type*/) override { unexpectedService(); }
	void cancelPopup() override { unexpectedService(); }
	void freezeWithError(char const* /*text*/) override { unexpectedService(); }
	bool isLayerCurrentlyOnTop(NumericLayer* /*layer*/) override { unexpectedService(); }
	void displayError(Error error) override { parameter_test::displayed_error = error; }
	void removeWorkingAnimation() override { unexpectedService(); }
	void displayLoadingAnimationText(char const* /*text*/, bool /*delayed*/, bool /*transparent*/) override {
		unexpectedService();
	}
	void removeLoadingAnimation() override { unexpectedService(); }
	bool hasPopup() override { unexpectedService(); }
	bool hasPopupOfType(PopupType /*type*/) override { unexpectedService(); }
	void consoleText(char const* /*text*/) override { unexpectedService(); }
	void timerRoutine() override { unexpectedService(); }
};
// Only static storage; constructing it throws nothing.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
TestDisplay test_display;
} // namespace
deluge::hid::Display* display = &test_display;

// No UI is shown: there's no current or root UI, UI mode or clip, and nothing to redraw. A test can put the save
// screen up, which is where a song is written from.
bool parameter_test::song_save_ui_open = false;
namespace deluge::gui {
UI* getCurrentUI() {
	return parameter_test::song_save_ui_open ? &saveSongUI : nullptr;
}
RootUI* getRootUI() {
	return nullptr;
}
bool isNoUIModeActive() {
	return true;
}
bool SoundEditor::inNoteEditor() {
	return false;
}
bool SoundEditor::inNoteRowEditor() {
	return false;
}
void changeRootUI(UI* /*newUI*/) {
	unexpectedService();
}
void renderUIsForOled() {
	unexpectedService();
}
void renderingNeededRegardlessOfUI(uint32_t /*whichMainRows*/, uint32_t /*whichSideRows*/) {
	unexpectedService();
}
void uiNeedsRendering(UI* /*ui*/, uint32_t /*whichMainRows*/, uint32_t /*whichSideRows*/) {
	unexpectedService();
}
bool ArrangerView::initiateXScroll(int32_t /*newScrollPos*/) {
	unexpectedService();
}
void ArrangerView::repopulateOutputsOnScreen(bool /*doRender*/) {
	unexpectedService();
}
void AutomationView::resetShortcutBlinking() {
	unexpectedService();
}
void InstrumentClipView::recalculateColours() {
	unexpectedService();
}
void SessionView::setLedStates() {
	unexpectedService();
}
void SessionView::transitionToSessionView() {
	unexpectedService();
}
void SessionView::transitionToViewForClip(Clip* /*clip*/) {
	unexpectedService();
}
void TimelineView::initiateXScroll(uint32_t /*newXScroll*/, int32_t /*numSquaresToScroll*/) {
	unexpectedService();
}
void TimelineView::initiateXZoom(int32_t /*zoomMagnitude*/, int32_t /*newScroll*/, uint32_t /*oldZoom*/) {
	unexpectedService();
}
void TimelineView::setTripletsLEDState() {
	unexpectedService();
}
void View::setActiveModControllableTimelineCounter(TimelineCounter* /*playPositionCounter*/,
                                                   bool /*shouldSendMidiFeedback*/) {
	unexpectedService();
}
void View::setKnobIndicatorLevels() {
	unexpectedService();
}
void View::setModLedStates() {
	unexpectedService();
}
} // namespace deluge::gui
// A region edit shorter than the loop reads a note row's position; the tests edit whole loops of clips.
uint32_t NoteRow::getLivePos(ModelStackWithNoteRow const* /*modelStack*/) {
	unexpectedService();
}
Clip* getCurrentClip() {
	return nullptr;
}
InstrumentClip* getCurrentInstrumentClip() {
	unexpectedService();
}
void InstrumentClipMinder::setLedStates() {
	unexpectedService();
}

// No playback runs, and nothing loads from SD.
namespace AudioEngine {
void routineWithClusterLoading(bool /*mayProcessUserActionsBetween*/) {
}
} // namespace AudioEngine
// Playback isn't run, so a clip expecting an event only counts it.
void PlaybackHandler::expectEvent() {
	++parameter_test::expected_events;
}
int32_t PlaybackHandler::getActualArrangementRecordPos() {
	unexpectedService();
}
namespace parameter_test {
int32_t elapsed_swung_ticks = -1;
}
int32_t PlaybackHandler::getNumSwungTicksInSinceLastActionedSwungTick(uint32_t* /*timeRemainder*/) {
	if (parameter_test::elapsed_swung_ticks >= 0) {
		return parameter_test::elapsed_swung_ticks;
	}
	unexpectedService();
}
bool Session::willClipContinuePlayingAtEnd(ModelStackWithTimelineCounter const* /*modelStack*/) {
	unexpectedService();
}
void SampleRecorder::abort() {
	unexpectedService();
}

// The song has no overdubs pending; the rest of the song's code isn't reached.
bool Song::deletePendingOverdubs(Output* /*onlyWithOutput*/, int32_t* /*originalClipIndex*/,
                                 bool /*createConsequencesForOtherLinearlyRecordingClips*/) {
	return false;
}
int32_t Song::getYScrollSongViewWithoutPendingOverdubs() {
	return songViewYScroll;
}
void Song::clearArrangementBeyondPos(int32_t /*pos*/, Action* /*action*/) {
	unexpectedService();
}
ParamManager* Song::getBackedUpParamManagerPreferablyWithClip(ModControllableAudio* /*modControllable*/, Clip* /*clip*/,
                                                              ParamManager* /*stealInto*/) {
	unexpectedService();
}
NoteRow* Song::findNoteRowForDrum(Kit* /*kit*/, Drum* /*drum*/, Clip* /*stopTraversalAtClip*/) {
	unexpectedService();
}
Clip* Song::getSyncScalingClip() {
	unexpectedService();
}
// While a test plays its clips, a clip is active as in the firmware, with no clip soloing.
bool Song::isClipActive(Clip const* clip) const {
	if (!parameter_test::clips_active) {
		unexpectedService();
	}
	return clip->soloingInSessionMode || clip->activeIfNoSolo;
}
namespace deluge::l10n {
// Popups the tests reach, e.g. for deleted automation, aren't shown.
char const* get(String /*string*/) {
	unexpectedService();
}
} // namespace deluge::l10n
namespace Buttons {
// Recording automation live with shift held deletes it instead; the tests don't hold shift.
bool isShiftButtonPressed() {
	return false;
}
} // namespace Buttons
void Song::setClipLength(Clip* /*clip*/, uint32_t /*newLength*/, Action* /*action*/, bool /*mayReSyncClip*/) {
	unexpectedService();
}

// Instrument clips, kits, note rows and sounds aren't linked, and their file loading isn't reached.
int32_t InstrumentClip::getNoteRowId(NoteRow* /*noteRow*/, int32_t /*noteRowIndex*/) {
	unexpectedService();
}
Drum* Kit::getDrumFromIndex(int32_t /*index*/) {
	unexpectedService();
}
int32_t Kit::getDrumIndex(Drum* /*drum*/) {
	unexpectedService();
}
SequenceDirection NoteRow::getEffectiveSequenceDirectionMode(ModelStackWithNoteRow const* /*modelStack*/) {
	unexpectedService();
}
bool NoteRow::hasIndependentPlayPos() {
	unexpectedService();
}
int32_t howMuchMoreMagnitude(uint32_t /*to*/, uint32_t /*from*/) {
	unexpectedService();
}
char const* launchStyleToString(LaunchStyle /*launchStyle*/) {
	unexpectedService();
}
char const* sequenceDirectionModeToString(SequenceDirection /*sequenceDirectionMode*/) {
	unexpectedService();
}
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const,cppcoreguidelines-avoid-non-const-global-variables)
