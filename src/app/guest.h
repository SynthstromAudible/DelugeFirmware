#pragma once

/// @file
/// @brief `deluge::app::Guest`: the host that runs the shell while scenes are open over the root view.

#include "app/ui_host.h"
#include "ui/shell/host_forwards.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

import std.compat;

namespace deluge::app {

/// @brief The guest: the host that runs the one shell (`UiHost`) while scenes are open over the root view.
///
/// The guest opens over the root view (`deluge::app::open_guest`) and pushes its scene onto the one stack, so a menu
/// opened over a root scene is the same shell's next scene and closes back to it.
///
/// @par The tick is the only thing that runs the shell
/// Input is fed, not answered: the board's events go into the shell's `InputLowering` queues, and routing happens in
/// `Shell::pump_input`, which only `Shell::tick` calls; the LEDs are composed and sent at the end of that same tick.
/// So a guest that asked for no wake is frozen, which is why the ask is made again wherever the wake is cancelled.
/// The wake is the host's (`wake_at`), cancelled by `change_root`, `guest_closed` and `open_guest` (`app/hosts.h`),
/// each before the `opened` or `focus_regained` that follows, so asking from those two is safe.
///
/// @par The gold knobs are the scenes' `ModKnobs`
/// The shell's router hands the gold knobs' turns and pushes and the mod buttons to the knobs' service; with no guest
/// open the root views reach the same service (`gui/ui/root_knobs`), and the two keep one focus, so what the knobs
/// point at is the same either side of an open guest. In the automation view's editor the knobs are the view's
/// (`forwardAutomationGoldTurn`, `forwardAutomationGoldPush`). The knob popup is a passive overlay: when only such
/// overlays are left the guest closes, and its close hook hands the popup on for the lifetime it had left.
///
/// @par Shift
/// The lowering is the one shift machine. Its sticky-shift setting is read from flash as the guest opens and set live
/// by the settings menu (`InputLowering::set_shift_is_sticky`); the hold time is seated on every event fed
/// (`UiHost::feed`).
class Guest {
public:
	/// @brief Build the guest over @p host's shell.
	/// @param host The shell, surfaces and clock the guest drives; the firmware's is `ui_host()`.
	explicit Guest(UiHost& host);
	Guest(const Guest&) = delete;
	Guest& operator=(const Guest&) = delete;
	Guest(Guest&&) = delete;
	Guest& operator=(Guest&&) = delete;
	~Guest() = default;

	/// @name The scene the guest opens on
	/// @{
	/// @brief Set what `opened()` pushes. A `SceneId` of `SceneKind::Null`, the default, resolves to no scene, so a
	///        caller that sets none gets a refused open rather than an empty guest.
	void set_initial_scene(deluge::ui::shell::SceneId initial) { initial_ = initial; }
	/// @brief What `opened()` will push.
	[[nodiscard]] deluge::ui::shell::SceneId initial_scene() const { return initial_; }
	/// @}

	/// @brief What the guest runs as it closes, before it empties its stack (installed by `wireShellGuestServices()`,
	///        which may name the scenes), given its clock and whether the popups stay: true when the root the guest
	///        closes onto keeps the popup-slot scenes over it; false when the stack is emptied and a knob popup still
	///        showing must be handed off.
	using CloseHook = void (*)(uint32_t now_ms, bool popups_stay);
	/// @brief Install @p hook, or none.
	static void set_close_hook(CloseHook hook);
	/// @brief The hook installed; none when none is.
	[[nodiscard]] static CloseHook close_hook();

	/// @brief Whether the root the guest closes onto keeps the popup-slot scenes over it: a root scene is up.
	[[nodiscard]] bool root_keeps_popups();

	/// @brief The shell this guest runs; the input lowering, the services and the tick are reached through here.
	[[nodiscard]] deluge::ui::shell::Shell& shell() { return host_.shell(); }

	/// @name Opening and closing
	/// @{
	/// @brief The guest opens: its stack starts again from the root, the sticky-shift setting is read, the services
	///        are wired, and the initial scene is pushed.
	/// @return Whether it opened; false when the initial scene was refused, and then no wake is asked for.
	bool opened();
	/// @brief The guest is the current host again (`deluge::app::open_guest`'s refusal, with the guest already open):
	/// the scene input
	///        reaches resumes, and a tick is asked for.
	void focus_regained();
	/// @brief Whether the guest is open over the root view.
	[[nodiscard]] bool is_open() const { return open_.load(std::memory_order_relaxed); }
	/// @brief The record of the guest (`deluge::app::open_guest`, `deluge::app::guest_closed`, a root change,
	/// `deluge::app::take_down_uis`). A guest no longer open
	///        stops the sample preview it was sounding.
	void set_open(bool open);
	/// @brief Mark this visit as one with no editor open: the drum creator's browser or take, opened straight over the
	///        clip view. Its close then saves nothing and leaves the audition alone, as `main`'s browser's and
	///        recorder's own exits did. Call it after the open succeeded; the next `opened()` forgets it.
	void mark_visit_without_editor() { visit_without_editor_ = true; }
	/// @brief A long BACK: the input top goes, and the guest closes when nothing above the root takes input.
	///        A slice out keeps the guest, as the slicer refuses BACK while it commits; a context menu stays, as
	///        `main`'s did.
	/// @return Whether the guest closed.
	bool exit();
	/// @brief Close the guest now, its whole stack with it, for a caller that changes the root on the same call and so
	///        cannot leave the close to the next tick (`forwardMenuViewButton`'s SESSION).
	void close_now() { close(); }
	/// @brief Every UI is being taken down under the guest (`deluge::app::take_down_uis`, a song load or a clear):
	/// every scene it holds
	///        ends now, each `on_exit` run (a recorder's take ends, attached to nothing), and the menu's song is
	///        forgotten. The slicer's held audition and the drum creator's drum are dropped whether the guest is open
	///        or not.
	void uis_taken_down();
	/// @}

	/// @name The tick
	/// @{
	/// @brief The guest's tick: the shell's, then what the scenes asked of the host during it (the menu's transitions,
	///        the browser's answers, the slicer's loads), then the close when nothing above the root takes input, else
	///        the next wake.
	void tick();
	/// @brief Ask for a tick at once when the shell has facts, notices or outcomes to take and the guest is open: one
	///        raised between ticks waits otherwise. Run on every pending-UI pass (`drain_notifications`).
	void wake_for_pending_facts();
	/// @brief Re-read the facts about the root view that the guest holds (`refreshShellRootFacts`), then the greyout
	///        and pad regions they decide: for whatever changes the root, or the automation view's editor, while the
	///        guest is up.
	static void refresh_root_facts();
	/// @}

	/// @brief While the shell reads the board: the guest's own arms for @p event (`ui::shell::HostForwards`).
	/// @return What became of it.
	deluge::ui::shell::HostForwards::Taken take_forwarded(const deluge::ui::shell::UiEvent& event, uint32_t now_ms);

private:
	/// @brief Ask for a tick soon (`arm_tick_soon`); while an offline stem export waits on the card, tick at once
	///        instead, since the sample clock the wake runs on hardly moves then.
	void arm_tick_soon();
	/// @brief Close the guest: the input fed since the last tick reaches the closing scenes, the settings are saved
	///        unless the visit opened no editor, the guest's own state goes, and the root view takes the focus back
	///        (`deluge::app::guest_closed`). The body of both close paths: `exit()`, and the tick's close when nothing
	///        above the root takes input (a short BACK at the menu's root). Asks for no wake:
	///        `deluge::app::guest_closed` cancels it.
	void close();
	/// @brief Empty the stack down to the root scene while a root view is up (the notices' scenes and the knob popup
	///        stay over it), or entirely when none is.
	void clear_to_root();
	/// @brief Run the tick a close would otherwise skip, so input fed since the last tick reaches the scenes it was fed
	///        to before they go. Ticks only when input is pending, and never inside its own tick.
	void flush_pending_input();
	/// @brief The shell's tick, as the guest.
	void tick_shell(uint32_t now_ms);
	/// @brief Hand a horizontal (@p horizontal) or vertical turn to the root scene, when the input top passes the
	///        scroll to the root (`Scene::passes_scroll_to_root`).
	/// @return Whether it was handed on.
	bool forward_root_scroll(bool horizontal, int32_t offset);
	/// @brief An encoder's turn's arms (`take_forwarded`): the automation editor's gold knobs and SELECT, the menu's
	/// and
	///        the marker editor's and the browser's turns, the root's scroll.
	deluge::ui::shell::HostForwards::Taken take_encoder(const deluge::ui::shell::UiEvent& event, uint32_t now_ms);

	UiHost& host_;
	/// The scene `opened()` pushes; `SceneKind::Null` until a caller sets one.
	deluge::ui::shell::SceneId initial_{};
	/// Whether the guest is open over the root (`is_open`); the audio tier reads it for the sample preview.
	std::atomic<bool> open_{false};
	/// Whether the visit now open is one with no editor (`mark_visit_without_editor`).
	bool visit_without_editor_ = false;
	/// `flush_pending_input`'s tick is running.
	bool flushing_ = false;
};

/// @brief The firmware's one guest, over `ui_host()`.
[[nodiscard]] Guest& guest();

/// @brief The guest's arms as the shell asks them while it reads the board (`Guest::take_forwarded`).
[[nodiscard]] deluge::ui::shell::HostForwards& guest_forwards();

} // namespace deluge::app
