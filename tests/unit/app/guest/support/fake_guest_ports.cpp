#include "fake_guest_ports.h"
#include "ui/shell/profile.h"

#include "app/hosts.h"
#include "app/ui_host.h"
#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/settings/runtime_feature_settings.h"
#include "ports/clip_view_transitions.h"
#include "ports/legacy_ui_modes.h"
#include "ports/shell_drum_creator.h"
#include "ports/view.h"
#include "processing/engines/sample_clock.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/scene.h"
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
SampleClock audioSampleTimer;
} // namespace AudioEngine

namespace fake_guest_ports {

int closed = 0;
double system_time_s = 0.0;
int service_wirings = 0;
int root_fact_refreshes = 0;
int transition_dispatches = 0;
std::function<void()> on_transition_dispatch{};
int browser_host_polls = 0;
int browser_answer_deliveries = 0;
std::function<void()> on_browser_answer_delivery{};
int menu_save_forwards = 0;
std::optional<ActionResult> menu_save_answer{};
int menu_view_forwards = 0;
std::optional<ActionResult> menu_view_answer{};
int menu_affect_entire_forwards = 0;
std::optional<ActionResult> menu_affect_entire_answer{};
bool settings_menu_closing = true;
int settings_saves = 0;
bool settings_save_saw_working = false;
bool settings_save_saw_close = false;
int drum_creator_discards = 0;
bool drum_creator_discard_saw_close = false;
bool slice_out = false;
int slicer_releases = 0;
bool slicer_release_saw_close = false;

int wake_asks = 0;

int32_t wake_asked_ms() {
	return deluge::app::wake_in().value_or(-1);
}

void reset() {
	closed = 0;
	system_time_s = 0.0;
	AudioEngine::audioSampleTimer = 0;
	service_wirings = 0;
	root_fact_refreshes = 0;
	transition_dispatches = 0;
	on_transition_dispatch = nullptr;
	browser_host_polls = 0;
	browser_answer_deliveries = 0;
	on_browser_answer_delivery = nullptr;
	menu_save_forwards = 0;
	menu_save_answer = std::nullopt;
	menu_view_forwards = 0;
	menu_view_answer = std::nullopt;
	menu_affect_entire_forwards = 0;
	menu_affect_entire_answer = std::nullopt;
	settings_menu_closing = true;
	settings_saves = 0;
	settings_save_saw_working = false;
	settings_save_saw_close = false;
	drum_creator_discards = 0;
	drum_creator_discard_saw_close = false;
	slice_out = false;
	slicer_releases = 0;
	slicer_release_saw_close = false;
	deluge::app::cancel_wake();
	wake_asks = 0;
	deluge::app::set_wake_request([](uint32_t /*in_ms*/) { ++wake_asks; });
	// `Guest::opened()` reads `ShiftIsSticky` out of the global below, and a spec that left it
	// set would change how a *later* example's shift tap behaves -- with the clock at 0, every tap
	// is shorter than `hold_time_ms` and would latch. `Rig` calls this in its constructor, so an
	// example that wants the feature on sets it after constructing its rig and before `open()`.
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShiftIsSticky, RuntimeFeatureStateToggle::Off);
}

} // namespace fake_guest_ports

// ---------------------------------------------------------------------------
// The scheduler's share: its clock (`getSystemTime()`, declared in `libdeluge/scheduler.h`), `extern "C"` as the
// scheduler's own declaration is.
// ---------------------------------------------------------------------------

extern "C" double getSystemTime() {
	return fake_guest_ports::system_time_s;
}

// ---------------------------------------------------------------------------
// app/hosts.cpp's share: `deluge::app::guest_closed`.
// ---------------------------------------------------------------------------

// No root view in this suite to hand focus to: the guest's last close step is counted.
void deluge::app::guest_closed() {
	fake_guest_ports::closed++;
}

// `ports/legacy_ui_modes.cpp`'s: this suite links no engine to tell, and no engine runs a count-in or a stem
// export.
namespace deluge::gui::ui {
void send_engine_decisions() {
}
bool engine_mode_active() {
	return false;
}
} // namespace deluge::gui::ui

// `ports/view.cpp`'s, which `Guest::take_encoder` gates the menu's turns on. Nothing is held in this
// suite, so every gate admits.
namespace deluge::ports::view {
bool held_within(deluge::ui::shell::Gestures /*allowed*/) {
	return true;
}
} // namespace deluge::ports::view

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
// one out-of-line member. `Guest::opened()` reads `ShiftIsSticky` out of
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
// storage/flash_storage.cpp's share: the one setting `Guest::opened()`
// reads out of it. `FlashStorage::holdTime` is the tap threshold in AUDIO
// SAMPLES, which the guest converts to the milliseconds `LoweringConfig` wants;
// the real translation unit is the whole settings reader and writer, which this
// suite does not build. `fake_guest_ports::reset()` puts it back to legacy's own
// default -- `defaultHoldTime (2) * kSampleRate / 20`
// (`resetSettings` in `storage/flash_storage.cpp`), i.e. 4410 samples and 100 ms.
// ---------------------------------------------------------------------------
namespace FlashStorage {
int32_t holdTime = (2 * kSampleRate) / 20;
} // namespace FlashStorage

// ---------------------------------------------------------------------------
// ports/shell_guest_services.cpp's share: the one function, recorded rather
// than performed. The real one constructs `services::ModKnobs`,
// `services::GlobalControls` and `services::MidiLearn` -- concrete classes over
// `model/` from the `deluge_ui_scenes` closure this suite deliberately never builds
// (`tests/trees/host/CMakeLists.txt`'s note, and `ports/shell_guest_services.h`'s own
// "why this is its own translation unit"). What a guest spec can say about it is
// that `opened()` calls it, which is what the counter is for; that the services
// it installs are the right ones is `tests/integration/ui/scenes/boot_wiring_spec.cpp`'s,
// where the real closure exists.
// ---------------------------------------------------------------------------
namespace deluge::gui::ui {
void wireShellGuestServices() {
	fake_guest_ports::service_wirings++;
}

// The menu's learn mode, which `Guest` asks for around a select turn. This suite has no menu: never in learn
// mode.

bool menuLearnMode() {
	return false;
}

std::optional<ActionResult> forwardAutomationButton(deluge::ui::shell::ButtonId, bool) {
	return std::nullopt;
}

std::optional<ActionResult> forwardMenuSaveButton(deluge::ui::shell::ButtonId, bool) {
	fake_guest_ports::menu_save_forwards++;
	return fake_guest_ports::menu_save_answer;
}

std::optional<ActionResult> forwardMenuViewButton(deluge::ui::shell::ButtonId, bool) {
	fake_guest_ports::menu_view_forwards++;
	return fake_guest_ports::menu_view_answer;
}

std::optional<ActionResult> forwardMenuAffectEntire(deluge::ui::shell::ButtonId, bool) {
	fake_guest_ports::menu_affect_entire_forwards++;
	return fake_guest_ports::menu_affect_entire_answer;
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

bool recorderPassesFillRelease(deluge::ui::shell::ButtonId b, bool on) {
	(void)b;
	(void)on;
	return false;
}

ActionResult rootViewButtonAction(deluge::ui::shell::ButtonId b, bool on) {
	(void)b;
	(void)on;
	return ActionResult::NOT_DEALT_WITH;
}

void dispatchMenuTransitions() {
	fake_guest_ports::transition_dispatches++;
	if (fake_guest_ports::on_transition_dispatch) {
		fake_guest_ports::on_transition_dispatch();
	}
}

void refreshShellRootFacts() {
	fake_guest_ports::root_fact_refreshes++;
}

void refreshShellRangeDisplay() {
}

void refreshShellDxColumn() {
}

void refreshShellSamplePreviewSounds() {
}

void clearShellSamplePreviewSounds() {
}

void forgetMenuContext() {
}

void forgetShellServicesSong() {
}

void endShellRecorderTakeForTeardown() {
}

// `ports/shell_slice_ops.cpp`'s share: the real one drives `SliceCore` over the current kit. This suite has no
// slicer: a spec says whether a slice is out, and the release records where in the close it ran.
void pollShellSlicer() {
}
bool shellSlicerBusy() {
	return false;
}
bool shellSliceOut() {
	return fake_guest_ports::slice_out;
}

void forgetShellDrumCreator() {
}

void releaseShellSlicerBeforeClose() {
	fake_guest_ports::slicer_releases++;
	fake_guest_ports::slicer_release_saw_close = fake_guest_ports::closed != 0;
}

bool hostInhibitsScreensaver() {
	return false;
}

bool stemExportRendersOffline() {
	return false;
}

bool settingsMenuClosing() {
	return fake_guest_ports::settings_menu_closing;
}

void saveSettings() {
	fake_guest_ports::settings_saves++;
	fake_guest_ports::settings_save_saw_working = deluge::base::notify::working_up();
	fake_guest_ports::settings_save_saw_close = fake_guest_ports::closed != 0;
}

void discardShellDrumCreatorBeforeClose() {
	fake_guest_ports::drum_creator_discards++;
	fake_guest_ports::drum_creator_discard_saw_close = fake_guest_ports::closed != 0;
}
} // namespace deluge::gui::ui

namespace deluge::ports {
void forgetRootViewOpens() {
}

// `ports/browser_host.cpp`'s poll: the real one reads `deluge::ui::scenes::browser::browser_scene()` and performs
// loads that name `soundEditor`, `AudioEngine`, `slicer`, `PadLEDs` (`origin/main:src/deluge/hid/led/pad_leds.h`) and
// `instrumentClipView`.
void pollShellBrowserHost() {
	fake_guest_ports::browser_host_polls++;
}

// The held-answer half of the same file, on the same terms; the callback lets an example record what the guest had
// done when it delivered.
void deliverShellBrowserAnswers() {
	fake_guest_ports::browser_answer_deliveries++;
	if (fake_guest_ports::on_browser_answer_delivery) {
		fake_guest_ports::on_browser_answer_delivery();
	}
}

bool shellVisitFellBackToEditor() {
	return false;
}
} // namespace deluge::ports

// The note-edit seam the host's guest close tells that held auditions leave the audition mode: the suite holds none.
namespace deluge::ports::note_edit {
void leave_audition_mode() {
}
} // namespace deluge::ports::note_edit
