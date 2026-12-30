#pragma once
#include "definitions_cxx.hpp"

#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <ostream>
#include <vector>

import deluge.midi.device;

/// @brief Test doubles for the ports (`src/deluge/ports`) and app functions the guest and its host call.
///
/// The host spec suite never builds the app's `deluge_app` closure (the note at the top of
/// `tests/trees/host/CMakeLists.txt`), and the ports are inside it. So this file defines the few functions the guest
/// reaches there, the same arrangement as `tests/unit/app/guest/support/fake_control_surface.cpp` (the board's
/// recorders) and
/// `tests/unit/ui/scenes/menu/support/fake_shortcuts.cpp` (the menu shortcut tables). Each one records that it was
/// called and does nothing else, which is what makes them observable: a spec can assert that `Guest::exit` closed the
/// guest, which is a fact about `deluge::app::guest_closed` and cannot be seen from inside the shell.
///
/// It also defines `deluge::ui::scenes::scene_registry()`, for the same reason and not the same shape:
/// `app/ui_host.cpp` builds the firmware's one `deluge::app::ui_host()` over the application's real scene table,
/// and that table odr-uses every scene -- the whole `deluge_ui_scenes` closure this suite does
/// not build. The fake returns an empty registry, so that host is inert; every example
/// builds its own `Guest` over its own table.
/// @brief Legacy's audio-sample counter, which `deluge::app::UiHost::now_ms()` reads at 44 samples a millisecond.
/// Defined
///        here, as the engine that counts it is not built: a spec sets it, and `reset()` puts it back to 0.
namespace AudioEngine {
extern uint32_t audioSampleTimer;
} // namespace AudioEngine

namespace fake_guest_ports {

/// @name Recorders
/// @{
/// How many times `deluge::app::guest_closed` was called.
extern int closed;
/// @}

/// @name The shell's wake
/// @{
/// @brief The delay, in milliseconds, of the shell's wake the guest last asked for (`deluge::app::wake_in`), or -1 for
///        none.
int32_t wake_asked_ms();
/// @brief How many times the shell's wake was asked for since `reset`.
extern int wake_asks;
/// @}

/// @name The scheduler's two answers, made settable
///
/// `getSystemTime()` is declared in `libdeluge/scheduler.h` and defined in the task scheduler, which this suite does
/// not build -- so it is defined here over the first variable. `isSDRoutineActive()` is the card-routine answer that
/// `sdRoutineLock` gives in main (`origin/main:src/deluge/extern.h`); nothing in the tree declares it, and this fake
/// defines it over the second variable so a spec can hold the card busy and show the guest's input does not depend on
/// it. The guest reads neither: its clock is `AudioEngine::audioSampleTimer` (above).
/// @{
/// What `getSystemTime()` returns, in seconds. The guest's clock is `AudioEngine::audioSampleTimer`, not this.
extern double system_time_s;
/// What `isSDRoutineActive()` returns.
extern bool sd_routine_active;
/// @}

/// @name What the guest calls out to, on the two paths this suite cannot build
/// @{
/// How many times `deluge::gui::ui::wireShellGuestServices()` was called. The real one lives in the
/// `deluge_ui_scenes` closure this suite never builds; see its own header for why the seam is a free
/// function rather than three members.
extern int service_wirings;

/// @brief How many times `deluge::gui::ui::refreshShellRootFacts()` was called. The real one asks the root UI and
///        writes the menu and the knobs, none of which this suite builds.
extern int root_fact_refreshes;
/// @brief How many times `deluge::gui::ui::dispatchMenuTransitions()` was called: the poll of the menu's transition
///        record. The real one reads the menu scene and drives the automation view, neither of which this suite builds;
///        what is left to assert here is that `Guest::tick` polls, once per tick, on every path through
///        it, and after `Shell::tick`.
extern int transition_dispatches;

/// @brief Called by the fake `dispatchMenuTransitions()`, after it bumps `transition_dispatches`.
///
/// The ordering questions this suite is about are all of the form "what had already happened when
/// the poll ran", and the answers live in the example's own rig -- how many events its scene had
/// been handed, whether `after_render` had run, whether the stack was still up. None of those is
/// visible from this file, so instead of guessing which of them to record, the fake calls back and
/// lets the example record whatever it is asking about. Empty by default; cleared by `reset()`.
extern std::function<void()> on_transition_dispatch;

/// @brief How many times the fake `pollShellBrowserHost()` has been called since `reset()`.
///
/// The real one is `ports/browser_host.cpp`'s, which names `browser_scene()` and so belongs to the
/// `deluge_ui_scenes` closure this suite never builds. What the poll does is
/// `tests/integration/ui/scenes/browser_choice_spec.cpp`'s; this counter keeps the guest linking here.
extern int browser_host_polls;

/// @brief How many times `deluge::ports::deliverShellBrowserAnswers()` was called since `reset()`.
///
/// The real one is `ports/browser_host.cpp`'s, which names `browser_scene()`. What this suite can see is
/// where the guest calls it outside its after-tick poll: as it closes and as every UI is taken down, after its stack's
/// exits have run.
extern int browser_answer_deliveries;

/// @brief Called by the fake `deliverShellBrowserAnswers()` after it bumps `browser_answer_deliveries`, so an example
///        can record what had happened when the delivery ran. Empty by default; cleared by `reset()`.
extern std::function<void()> on_browser_answer_delivery;

/// @}

/// @name The menu's forwards and the guest's close steps
///
/// The guest acts on what the forwards answer -- a value is returned in place of feeding the shell, `std::nullopt`
/// feeds it -- so each fake answers a settable value. What is assertable here is the guest's side: that each hook
/// consults its function and what it does with either answer.
/// @{
/// How many times `forwardMenuSaveButton()` was called, and what it answers (`std::nullopt` by default).
extern int menu_save_forwards;
extern std::optional<ActionResult> menu_save_answer;
extern int menu_view_forwards;
extern std::optional<ActionResult> menu_view_answer;
extern int menu_affect_entire_forwards;
extern std::optional<ActionResult> menu_affect_entire_answer;

/// How many times `saveSettingsBeforeClose()` was called.
extern int settings_saves;
/// What `shellSliceOut()` answers: whether a slice is out. False by default.
extern bool slice_out;
/// How many times `releaseShellSlicerBeforeClose()` was called.
extern int slicer_releases;
/// Whether `deluge::app::guest_closed` had already run when `releaseShellSlicerBeforeClose()` was called. Must be
/// false: a load the close leaves out is dropped before the UI beneath gets focus.
extern bool slicer_release_saw_close;
/// How many times `discardShellDrumCreatorBeforeClose()` was called.
extern int drum_creator_discards;
/// Whether `deluge::app::guest_closed` had already run when `discardShellDrumCreatorBeforeClose()` was called. Must be
/// false: legacy's `SampleBrowser::exitAction` deletes the drum before `Browser::exitAction` closes.
extern bool drum_creator_discard_saw_close;
/// Whether `deluge::app::guest_closed` had already run when `saveSettingsBeforeClose()` was called. Must be false:
/// legacy saves before `exitCompletely`'s `close()` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`).
extern bool settings_save_saw_close;
/// @}

/// @brief Clear every recorder, and put the clock and the SD lock back to 0 / false.
void reset();

} // namespace fake_guest_ports
