#include "fake_legacy_ui.h"
#include "board_layout.hpp"
#include "hid/button.h"

#include "definitions_cxx.hpp"
#include "gui/ui/shell_drum_creator.h"
#include "gui/ui/shell_note_mode.h"
#include "gui/ui/shell_pad_forward.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/clip_view_transitions.h"
#include "hid/buttons.h"
#include "memory/heaps.h"
#include "model/settings/runtime_feature_settings.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/scene.h"
#include "util/misc.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <new>
#include <optional>
#include <span>
#include <vector>

import deluge.midi.device;
import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace AudioEngine {
uint32_t audioSampleTimer = 0;
} // namespace AudioEngine

namespace fakelegacyui {

std::vector<UI*> closed;
int oled_redraws = 0;
std::vector<uint32_t> modes_exited;
int mod_encoder_actions = 0;
int mod_button_actions = 0;
int mod_encoder_button_actions = 0;
int graphics_routines = 0;
int base_learn_offers = 0;
std::vector<RenderRequest> render_requests;
std::vector<UiCall> ui_calls;
double system_time_s = 0.0;
bool sd_routine_active = false;
bool shift_button_pressed = false;
bool shift_stuck = false;
int knob_indicator_clears = 0;
bool knob_clear_saw_close = false;
int service_wirings = 0;
int action_dispatches = 0;
int root_fact_refreshes = 0;
bool root_takes_audition = false;
int clip_audition_forwards = 0;
PadCall last_clip_audition{};
int transition_dispatches = 0;
std::function<void()> on_action_dispatch{};
int browser_host_polls = 0;
int browser_answer_deliveries = 0;
std::function<void()> on_browser_answer_delivery{};
int pad_forwards = 0;
PadCall last_pad_forward{};
int marker_sidebar_requests = 0;
bool marker_sidebar_answer = false;
int note_button_forwards = 0;
NoteButtonCall last_note_button{};
std::optional<ActionResult> note_button_answer{};
int note_horizontal_forwards = 0;
int32_t last_note_horizontal_offset = 0;
std::optional<ActionResult> note_horizontal_answer{};
int note_vertical_forwards = 0;
NoteVerticalCall last_note_vertical{};
std::optional<ActionResult> note_vertical_answer{};
int menu_save_forwards = 0;
std::optional<ActionResult> menu_save_answer{};
int menu_view_forwards = 0;
std::optional<ActionResult> menu_view_answer{};
std::optional<deluge::gui::ui::ShortcutPadGate> shortcut_gate{};
bool sequence_direction_answer = false;
int menu_affect_entire_forwards = 0;
std::optional<ActionResult> menu_affect_entire_answer{};
int note_mode_exits = 0;
bool note_exit_saw_close = false;
int settings_saves = 0;
bool settings_save_saw_close = false;
int drum_creator_discards = 0;
bool drum_creator_discard_saw_close = false;
bool slice_out = false;
int slicer_releases = 0;
bool slicer_release_saw_close = false;
bool note_exit_saw_knob_clear = false;
std::vector<TimerArm> timer_arms;
std::vector<TimerName> timer_unsets;

int32_t ui_specific_armed_ms() {
	if (!uiTimerManager.isTimerSet(TimerName::UI_SPECIFIC)) {
		return -1;
	}
	for (size_t i = timer_arms.size(); i-- > 0;) {
		if (timer_arms[i].which == TimerName::UI_SPECIFIC) {
			return timer_arms[i].ms;
		}
	}
	return -1;
}

UI* current_ui = nullptr;

void reset() {
	closed.clear();
	oled_redraws = 0;
	modes_exited.clear();
	mod_encoder_actions = 0;
	mod_button_actions = 0;
	mod_encoder_button_actions = 0;
	graphics_routines = 0;
	base_learn_offers = 0;
	render_requests.clear();
	ui_calls.clear();
	system_time_s = 0.0;
	AudioEngine::audioSampleTimer = 0;
	sd_routine_active = false;
	shift_button_pressed = false;
	shift_stuck = false;
	knob_indicator_clears = 0;
	knob_clear_saw_close = false;
	service_wirings = 0;
	action_dispatches = 0;
	root_fact_refreshes = 0;
	root_takes_audition = false;
	clip_audition_forwards = 0;
	last_clip_audition = {};
	transition_dispatches = 0;
	on_action_dispatch = nullptr;
	browser_host_polls = 0;
	browser_answer_deliveries = 0;
	on_browser_answer_delivery = nullptr;
	pad_forwards = 0;
	last_pad_forward = PadCall{};
	marker_sidebar_requests = 0;
	marker_sidebar_answer = false;
	note_button_forwards = 0;
	last_note_button = NoteButtonCall{};
	note_button_answer = std::nullopt;
	note_horizontal_forwards = 0;
	last_note_horizontal_offset = 0;
	note_horizontal_answer = std::nullopt;
	note_vertical_forwards = 0;
	last_note_vertical = NoteVerticalCall{};
	note_vertical_answer = std::nullopt;
	menu_save_forwards = 0;
	menu_save_answer = std::nullopt;
	menu_view_forwards = 0;
	menu_view_answer = std::nullopt;
	shortcut_gate = std::nullopt;
	sequence_direction_answer = false;
	menu_affect_entire_forwards = 0;
	menu_affect_entire_answer = std::nullopt;
	note_mode_exits = 0;
	note_exit_saw_close = false;
	settings_saves = 0;
	settings_save_saw_close = false;
	drum_creator_discards = 0;
	drum_creator_discard_saw_close = false;
	slice_out = false;
	slicer_releases = 0;
	slicer_release_saw_close = false;
	note_exit_saw_knob_clear = false;
	timer_arms.clear();
	timer_unsets.clear();
	for (int32_t i = 0; i < util::to_underlying(TimerName::NUM_TIMERS); i++) {
		uiTimerManager.getTimer(static_cast<TimerName>(i)).active = false;
	}
	// `ShellHostUI::opened()` reads `ShiftIsSticky` out of the global below, and a spec that left it
	// set would change how a *later* example's shift tap behaves -- with the clock at 0, every tap
	// is shorter than `hold_time_ms` and would latch. `Rig` calls this in its constructor, so an
	// example that wants the feature on sets it after constructing its rig and before `open()`.
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShiftIsSticky, RuntimeFeatureStateToggle::Off);
}

} // namespace fakelegacyui

// ---------------------------------------------------------------------------
// gui/ui_timer_manager.cpp's share: the one global and the five out-of-line
// members. The real file drags in `soundEditor`, `view`, every legacy view and
// `AudioEngine::audioSampleTimer`; what a guest spec needs is only that an arm
// is recorded with its duration and that `isTimerSet` answers honestly.
//
// `routine()` is deliberately a no-op rather than a reimplementation of
// `gui/ui_timer_manager.cpp`: dispatching would need `getCurrentUI()`,
// which needs the whole `uiNavigationHierarchy` this suite does not build. A
// spec that wants the tick chain calls `timerCallback()` itself, at the moment
// the recorded arm says the manager would have.
// ---------------------------------------------------------------------------

UITimerManager uiTimerManager{};

UITimerManager::UITimerManager() {
	timeNextEvent = 2147483647;
}

void UITimerManager::routine() {
}

void UITimerManager::setTimer(TimerName which, int32_t ms) {
	fakelegacyui::timer_arms.push_back(fakelegacyui::TimerArm{which, ms});
	getTimer(which).active = true;
}

void UITimerManager::setTimerSamples(TimerName which, int32_t samples) {
	// The real conversion, run backwards, so a spec reads one unit: `setTimer` is
	// `setTimerSamples(which, ms * 44)` (`gui/ui_timer_manager.cpp`).
	fakelegacyui::timer_arms.push_back(fakelegacyui::TimerArm{which, samples / 44});
	getTimer(which).active = true;
}

void UITimerManager::unsetTimer(TimerName which) {
	fakelegacyui::timer_unsets.push_back(which);
	getTimer(which).active = false;
}

bool UITimerManager::isTimerSet(TimerName which) {
	return getTimer(which).active;
}

void UITimerManager::workOutNextEventTime() {
}

// ---------------------------------------------------------------------------
// The scheduler's share: the two answers the
// scheduler gives (`getSystemTime()`, declared in `libdeluge/scheduler.h`, and the card-routine answer
// `isSDRoutineActive()`, which stands for main's `sdRoutineLock`, `origin/main:src/deluge/extern.h`; nothing in the
// tree declares or calls it). `extern "C"` as the scheduler's own declarations are.
// ---------------------------------------------------------------------------

extern "C" double getSystemTime() {
	return fakelegacyui::system_time_s;
}

extern "C" bool isSDRoutineActive(void) {
	return fakelegacyui::sd_routine_active;
}

// ---------------------------------------------------------------------------
// gui/ui/ui.cpp's share: the seven non-inline members of `UI`, plus `closeUI`
// and `renderUIsForOled`, which two of them call.
// ---------------------------------------------------------------------------

// `UI::UI` (`gui/ui/ui.cpp`) sets exactly one thing, and it is the field legacy's OLED
// transparency actually lives in -- the one `canSeeViewUnderneath()` is NOT (see
// `ShellHostUI::canSeeViewUnderneath`). Reproduced rather than approximated so a spec can read it.
UI::UI() {
	oledShowsUIUnderneath = false;
}

// The three mod hooks forward to `view` in legacy (`UI::modEncoderAction`, `UI::modButtonAction` and
// `UI::modEncoderButtonAction` in `gui/ui/ui.cpp`). `view` is the legacy `View` global; here they only record, which is
// enough for the one thing a guest spec asks of them -- that they still exist and that `ShellHostUI` does not override
// them.
void UI::modEncoderAction(int32_t whichModEncoder, int32_t offset) {
	(void)whichModEncoder;
	(void)offset;
	fakelegacyui::mod_encoder_actions++;
}

void UI::modButtonAction(uint8_t whichButton, bool on) {
	(void)whichButton;
	(void)on;
	fakelegacyui::mod_button_actions++;
}

void UI::modEncoderButtonAction(uint8_t whichModEncoder, bool on) {
	(void)whichModEncoder;
	(void)on;
	fakelegacyui::mod_encoder_button_actions++;
}

// `UI::graphicsRoutine` (`gui/ui/ui.cpp`) runs the ROOT view's per-frame animation when
// `canSeeViewUnderneath()` says the root is still visible. There is no root UI in this suite, so
// the fake records the call and evaluates the predicate the real one gates on -- which is the half
// a guest spec cares about.
void UI::graphicsRoutine() {
	fakelegacyui::graphics_routines++;
	(void)canSeeViewUnderneath();
}

void UI::displayOrLanguageChanged() {
	renderUIsForOled();
}

// The MIDI-learn offers' base answers are the song view's learn (`gui/ui/ui.cpp`), and there is no `View` here: they
// record the offer and use nothing.
bool UI::noteOnReceivedForMidiLearn(deluge::midi::GroupRef, int32_t, int32_t, int32_t) {
	fakelegacyui::base_learn_offers++;
	return false;
}

bool UI::pcReceivedForMidiLearn(deluge::midi::GroupRef, int32_t, int32_t) {
	fakelegacyui::base_learn_offers++;
	return false;
}

bool UI::ccReceivedForMidiLearn(deluge::midi::GroupRef, int32_t, int32_t, int32_t) {
	fakelegacyui::base_learn_offers++;
	return false;
}

bool UI::pitchBendReceivedForMidiLearn(deluge::midi::GroupRef, int32_t, uint8_t, uint8_t) {
	fakelegacyui::base_learn_offers++;
	return false;
}

void UI::close() {
	closeUI(this);
}

void closeUI(UI* uiToClose) {
	fakelegacyui::closed.push_back(uiToClose);
	fakelegacyui::ui_calls.push_back(fakelegacyui::UiCall::Close);
}

// `getCurrentUI` (`gui/ui/ui.cpp`) reads `uiNavigationHierarchy`, which this suite does
// not build. `ShellHostUI::rearmTimer` asks it anyway -- it refuses to arm `TimerName::UI_SPECIFIC`
// for a UI that is no longer current -- so the fake answers whatever the rig declared. See
// `fakelegacyui::current_ui` for why that declaration is the honest model rather than a shim.
UI* getCurrentUI() {
	return fakelegacyui::current_ui;
}

// No root view in this suite: the guest keeps no root scene across its sessions (`ShellHostUI::clearToRoot`).
RootUI* getRootUI() {
	return nullptr;
}

// `isUIOpen` walks the same hierarchy; the UI the rig declared current is the one open.
bool isUIOpen(UI* ui) {
	return ui == fakelegacyui::current_ui;
}

void exitUIMode(uint32_t uiMode) {
	fakelegacyui::modes_exited.push_back(uiMode);
}

// `gui/ui/ui.cpp`'s, which `ShellHostUI::closeGuest` ends as `SoundEditor::exitCompletely` does.
UiModeWord currentUIMode;

// `gui/ui/legacy_ui_modes.cpp`'s: this suite links no engine to tell, so a write of the mode tells nobody, and no
// engine runs a count-in or a stem export.
namespace deluge::gui::ui {
void send_engine_decisions() {
}
bool engine_mode_active() {
	return false;
}
} // namespace deluge::gui::ui

// `ui.cpp`'s list and check, which `ShellHostUI::selectEncoderAction` gates the menu's
// turns on. This suite never sets a UI mode, and with none on every list admits it.
const uint32_t selectEncoderUIModes[] = {0};
bool isUIModeWithinRange(const uint32_t* /*modes*/) {
	return true;
}

void renderUIsForOled() {
	fakelegacyui::oled_redraws++;
}

void uiNeedsRendering(UI* ui, uint32_t whichMainRows, uint32_t whichSideRows) {
	fakelegacyui::render_requests.push_back(fakelegacyui::RenderRequest{ui, whichMainRows, whichSideRows});
	fakelegacyui::ui_calls.push_back(fakelegacyui::UiCall::Render);
}

// ---------------------------------------------------------------------------
// src/ui/scenes/registry.cpp's and profile.cpp's share: an empty table and the shell's own profile (no l10n hook), so
// the one global exists.
// ---------------------------------------------------------------------------
namespace deluge::ui::scenes {

deluge::ui::shell::SceneRegistry scene_registry() {
	return deluge::ui::shell::SceneRegistry{std::span<deluge::ui::shell::Scene* const>{}};
}

const deluge::ui::shell::BoardProfile& deluge_profile() {
	return deluge::ui::shell::deluge_profile();
}

} // namespace deluge::ui::scenes

// ---------------------------------------------------------------------------
// model/settings/runtime_feature_settings.cpp's share: the one global, and the
// one out-of-line member. `ShellHostUI::opened()` reads `ShiftIsSticky` out of
// it to seed the shell's own copy of the setting, and `get()` is already inline
// in the header (`RuntimeFeatureSettings::get`), so all this
// suite needs is storage plus a constructor -- the real one reads a file.
// A spec sets the value through `set()`, which is inline too.
// ---------------------------------------------------------------------------
RuntimeFeatureSettings runtimeFeatureSettings;

RuntimeFeatureSettings::RuntimeFeatureSettings() = default;

// The clip transitions are the scenes library's, which this tree does not link: the runtime's tick has none to drive.
namespace deluge::gui {
void clip_transition_before_tick(uint32_t /*now_ms*/) {
}
void clip_transition_after_tick() {
}
} // namespace deluge::gui

// Its two `deluge::vector` members pull in `external_allocator`, whose deallocate calls
// `deluge::memory::dealloc` (`memory/external_allocator.h`) -- named by the vectors' destructors
// whether or not they ever hold anything. The real pair is the GMA. Forwarding to the host
// allocator keeps them honest rather than aborting: an empty vector frees nothing, and a spec that
// somehow made one grow would still be correct instead of leaking.

namespace deluge::memory {
void* alloc_external(std::size_t size, std::size_t align) {
	return ::operator new(size, std::align_val_t{align});
}
void dealloc(void* ptr) {
	::operator delete(ptr);
}
} // namespace deluge::memory

// ---------------------------------------------------------------------------
// storage/flash_storage.cpp's share: the one setting `ShellHostUI::opened()`
// reads out of it. `FlashStorage::holdTime` is the tap threshold in AUDIO
// SAMPLES, which the guest converts to the milliseconds `LoweringConfig` wants;
// the real translation unit is the whole settings reader and writer, which this
// suite does not build. `fakelegacyui::reset()` puts it back to legacy's own
// default -- `defaultHoldTime (2) * kSampleRate / 20`
// (`resetSettings` in `storage/flash_storage.cpp`), i.e. 4410 samples and 100 ms.
// ---------------------------------------------------------------------------
namespace FlashStorage {
int32_t holdTime = (2 * kSampleRate) / 20;
} // namespace FlashStorage

// ---------------------------------------------------------------------------
// hid/led/indicator_leds.cpp's share of the guest's close path. The real file is
// the whole LED driver plus its blink timers; `clearKnobIndicatorLevels` is the
// one symbol `ShellHostUI::exitUI` names, and what a spec is about is that it
// was called, once, before `close()`.
// ---------------------------------------------------------------------------
namespace indicator_leds {
void clearKnobIndicatorLevels() {
	fakelegacyui::knob_indicator_clears++;
	// The **order** matters and is what this records: `closeUI` hands focus to the UI beneath on the
	// same call (`gui/ui/ui.cpp`) and that is what re-fills the rings, so a clear made after the
	// close blanks rings nothing then refreshes. True here means the close had already happened.
	fakelegacyui::knob_clear_saw_close = !fakelegacyui::closed.empty();
}
} // namespace indicator_leds

// ---------------------------------------------------------------------------
// gui/ui/shell_guest_services.cpp's share: the one function, recorded rather
// than performed. The real one constructs `services::ModKnobs`,
// `services::GlobalControls` and `services::MidiLearn` -- concrete classes over
// `model/` from the `deluge_ui_scenes` closure this suite deliberately never builds
// (`tests/trees/host/CMakeLists.txt`'s note, and `gui/ui/shell_guest_services.h`'s own
// "why this is its own translation unit"). What a guest spec can say about it is
// that `opened()` calls it, which is what the counter is for; that the services
// it installs are the right ones is `tests/integration/ui/scenes/boot_wiring_spec.cpp`'s,
// where the real closure exists.
// ---------------------------------------------------------------------------
namespace deluge::gui::ui {
void wireShellGuestServices() {
	fakelegacyui::service_wirings++;
}

// The menu's UI-mode gates and learn mode, which `ShellHostUI` asks for around a button and a select turn. This suite
// has no menu: no gate to refresh, and never in learn mode.
void refreshMenuModeGates() {
}

bool menuLearnMode() {
	return false;
}

// `gui/ui/shell_action_dispatch.cpp`'s share, on the terms of the one above: the real one
// reads `deluge::ui::scenes::menu_scene()` and its arms name `performanceView`, `audioClipView`,
// `stemExport`, `soundEditor` and
// `hid::display::Screensaver` -- the `deluge_ui_scenes` and legacy-view closures this suite never
// builds. The counter and the callback are what let
// `tests/unit/deluge/gui/shell_action_dispatch_spec.cpp` ask the only questions that live on this side of that seam:
// whether `ShellHostUI::timerCallback` polls at all, how often, on which paths, and after what.
std::optional<ActionResult> forwardAutomationButton(deluge::hid::Button, bool) {
	return std::nullopt;
}

std::optional<ActionResult> forwardMenuSaveButton(deluge::hid::Button, bool) {
	fakelegacyui::menu_save_forwards++;
	return fakelegacyui::menu_save_answer;
}

std::optional<ActionResult> forwardMenuViewButton(deluge::hid::Button, bool) {
	fakelegacyui::menu_view_forwards++;
	return fakelegacyui::menu_view_answer;
}

std::optional<ActionResult> forwardMenuAffectEntire(deluge::hid::Button, bool) {
	fakelegacyui::menu_affect_entire_forwards++;
	return fakelegacyui::menu_affect_entire_answer;
}

bool automationEditorTakesKnobs() {
	return false;
}
void forwardAutomationGoldTurn(int32_t, int32_t) {
}
void forwardAutomationGoldPush(uint8_t, bool) {
}
bool forwardAutomationSelectTurn(int8_t) {
	return false;
}
std::optional<ActionResult> forwardMenuHorizontal(int32_t, uint32_t) {
	return std::nullopt;
}
std::optional<ActionResult> forwardMenuVertical(int32_t) {
	return std::nullopt;
}

std::optional<ActionResult> forwardBrowserVertical(int32_t) {
	return std::nullopt;
}

std::optional<ActionResult> forwardMarkerVertical(int32_t) {
	return std::nullopt;
}

bool browserTakesRecord() {
	return false;
}

bool patternBrowserTakesPlay() {
	return false;
}

bool recorderTakesRecord(bool on) {
	(void)on;
	return false;
}

bool recorderPassesFillRelease(deluge::hid::Button b, bool on) {
	(void)b;
	(void)on;
	return false;
}

ActionResult rootViewButtonAction(deluge::hid::Button b, bool on) {
	(void)b;
	(void)on;
	return ActionResult::NOT_DEALT_WITH;
}

void dispatchMenuTransitions() {
	fakelegacyui::transition_dispatches++;
}

void refreshShellRootFacts() {
	fakelegacyui::root_fact_refreshes++;
}

bool routeTempoTurn(int8_t /*offset*/) {
	return false;
}

void refreshShellRangeDisplay() {
}

void refreshShellDxColumn() {
}

void refreshShellSamplePreviewSounds() {
}

void forgetMenuContext() {
}

void forgetShellServicesSong() {
}

void mirrorShellLearnUiMode() {
}

void endShellRecorderTakeForTeardown() {
}

void dispatchShellActions() {
	fakelegacyui::action_dispatches++;
	if (fakelegacyui::on_action_dispatch) {
		fakelegacyui::on_action_dispatch();
	}
}

void discardShellActionsBeforeClose() {
}

// `gui/ui/browser_host.cpp`'s poll: the real one reads `deluge::ui::scenes::browser::browser_scene()` and performs
// loads that name `soundEditor`, `AudioEngine`, `slicer`, `PadLEDs` and `instrumentClipView`.
void pollShellBrowserHost() {
	fakelegacyui::browser_host_polls++;
}

// The held-answer half of the same file, on the same terms; the callback lets an example record what the guest had
// done when it delivered.
void deliverShellBrowserAnswers() {
	fakelegacyui::browser_answer_deliveries++;
	if (fakelegacyui::on_browser_answer_delivery) {
		fakelegacyui::on_browser_answer_delivery();
	}
}

// `gui/ui/shell_slice_ops.cpp`'s share: the real one drives `SliceCore` over the current kit. This suite has no
// slicer: a spec says whether a slice is out, and the release records where in the close it ran.
void pollShellSlicer() {
}
bool shellVisitFellBackToEditor() {
	return false;
}
bool shellSlicerBusy() {
	return false;
}
bool shellSliceOut() {
	return fakelegacyui::slice_out;
}

void forgetShellDrumCreator() {
}

void releaseShellSlicerBeforeClose() {
	fakelegacyui::slicer_releases++;
	fakelegacyui::slicer_release_saw_close = !fakelegacyui::closed.empty();
}

// `gui/ui/shell_pad_forward.cpp`'s share, on exactly the same terms as the two above: the real one
// names `keyboardScreen`, `instrumentClipView`, `performanceView`, `automationView` and
// `deluge::ui::scenes::menu_scene()` -- the `deluge_ui_scenes` and legacy-view closures this suite never
// builds. The counter and the recorded arguments are what let `shell_host_ui_pad_input_spec.cpp` ask the only
// question that lives on this side of that seam: whether `ShellHostUI::padAction` forwards a pad the
// scene did not claim, and with which coordinates and velocity -- not which arm the real decision
// takes, which is `tests/integration/ui/scenes/pad_forward_spec.cpp`'s, in the binary where the real legacy
// views exist.
PadForwardTarget forwardGridPad(int32_t x, int32_t y, int32_t velocity) {
	fakelegacyui::pad_forwards++;
	fakelegacyui::last_pad_forward = fakelegacyui::PadCall{x, y, velocity};
	return PadForwardTarget::None;
}

// The clip-type half of the marker's audition arm is the real file's; here only that the pad was handed over.
void forwardClipAuditionPad(int32_t x, int32_t y, int32_t velocity) {
	fakelegacyui::clip_audition_forwards++;
	fakelegacyui::last_clip_audition = fakelegacyui::PadCall{x, y, velocity};
}

// The same file's root-UI question for the shortcut gate: no root view keeps a pad here, as none is the automation
// view.
ShortcutPadGate shortcutPadGate(bool shift) {
	if (fakelegacyui::shortcut_gate) {
		return *fakelegacyui::shortcut_gate;
	}
	return shift ? ShortcutPadGate::Shift : ShortcutPadGate::Forward;
}

bool takeSequenceDirectionShortcut(int32_t, int32_t) {
	return fakelegacyui::sequence_direction_answer;
}

bool rootKeepsShortcutPad(int32_t, int32_t) {
	return false;
}

bool rootTakesAuditionPad() {
	return fakelegacyui::root_takes_audition;
}

// The same file's root-UI question for the marker's sidebar: the real one reads `getRootUI()` and
// draws through `instrumentClipView`, neither of which this suite builds.
bool renderClipViewSidebarUnderMarker(uint32_t, Color[][kDisplayWidth + kSideBarWidth],
                                      uint8_t[][kDisplayWidth + kSideBarWidth]) {
	fakelegacyui::marker_sidebar_requests++;
	return fakelegacyui::marker_sidebar_answer;
}

// `gui/ui/shell_note_mode.cpp`'s share, on the same terms as `forwardGridPad` above except for the
// answer: the guest acts on what these return, so each answers the settable value
// `tests/unit/deluge/gui/support/fake_legacy_ui.h` names rather than a fixed one. The real ones read
// `deluge::ui::scenes::menu_scene()` and call `instrumentClipView` -- which arm they take is
// `tests/integration/ui/scenes/note_mode_spec.cpp`'s.
std::optional<ActionResult> forwardNoteButton(deluge::hid::Button b, bool on) {
	fakelegacyui::note_button_forwards++;
	fakelegacyui::last_note_button = fakelegacyui::NoteButtonCall{b, on};
	return fakelegacyui::note_button_answer;
}

std::optional<ActionResult> forwardNoteHorizontalEncoder(int32_t offset) {
	fakelegacyui::note_horizontal_forwards++;
	fakelegacyui::last_note_horizontal_offset = offset;
	return fakelegacyui::note_horizontal_answer;
}

std::optional<ActionResult> forwardNoteVerticalEncoder(int32_t offset) {
	fakelegacyui::note_vertical_forwards++;
	fakelegacyui::last_note_vertical = fakelegacyui::NoteVerticalCall{offset};
	return fakelegacyui::note_vertical_answer;
}

void exitNoteModeBeforeClose() {
	fakelegacyui::note_mode_exits++;
	// The order, recorded the way `clearKnobIndicatorLevels` records its own: legacy's note arms run
	// before `exitCompletely`'s `close()` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), and `closeGuest` puts
	// the call below the indicator clear.
	fakelegacyui::note_exit_saw_close = !fakelegacyui::closed.empty();
	fakelegacyui::note_exit_saw_knob_clear = fakelegacyui::knob_indicator_clears > 0;
}

bool hostInhibitsScreensaver() {
	return false;
}

bool stemExportRendersOffline() {
	return false;
}

void saveSettingsBeforeClose() {
	fakelegacyui::settings_saves++;
	fakelegacyui::settings_save_saw_close = !fakelegacyui::closed.empty();
}

void discardShellDrumCreatorBeforeClose() {
	fakelegacyui::drum_creator_discards++;
	fakelegacyui::drum_creator_discard_saw_close = !fakelegacyui::closed.empty();
}
} // namespace deluge::gui::ui

// `hid/buttons.cpp`'s share of legacy state `ShellHostUI` reads directly rather than through the
// shell: see the docblock on `fakelegacyui::shift_button_pressed` in the header for why this suite
// cannot link the real one.
namespace deluge::gui::shell_host {
void forgetRootViewOpens() {
}
} // namespace deluge::gui::shell_host

namespace Buttons {
bool isShiftButtonPressed() {
	return fakelegacyui::shift_button_pressed;
}
bool isShiftStuck() {
	return fakelegacyui::shift_stuck;
}
bool isButtonPressed(deluge::hid::Button b) {
	(void)b;
	return false; // no button held: the suite drives the shell, never legacy's matrix
}
} // namespace Buttons

// The note-edit seam the host's guest close tells that held auditions leave the audition mode: the suite holds none.
namespace deluge::gui::ui::note_edit {
void leave_audition_mode() {
}
} // namespace deluge::gui::ui::note_edit
