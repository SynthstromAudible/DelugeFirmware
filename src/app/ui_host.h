#pragma once

/// @file
/// @brief `deluge::app::UiHost`: the firmware's one shell, with its surfaces, clock, tick and wake.

#include "app/ui_clock.h"
#include "definitions_cxx.hpp" // USE_DEFAULT_VELOCITY
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "project/while_recording.h"
#include "ui/shell/board_surfaces.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

import std.compat;

import deluge.midi.device;

namespace deluge::gui::ui {
class ShellHostUI;
} // namespace deluge::gui::ui

namespace deluge::app {

/// @brief The host whose tick runs the shell: the root view, which hosts the root scene, or the guest open over it.
enum class Host : uint8_t { Root, Guest };

/// @brief The firmware's one shell: its surfaces, its clock, its tick and its wake, shared by the root view and the
///        guest open over it.
///
/// A host owns none of these. It feeds input into `shell()`, calls `tick` on its turn, and asks for its next tick with
/// `rearm`; the one stack is this object's, so a menu opened over a root scene is the same shell's next scene. The ui
/// tick job runs the current host's tick when the wake is due (`tick_ui`, `app/entry.h`).
class UiHost {
public:
	/// @brief Build the shell over @p board and @p registry.
	/// @param registry The application's scene table. `Shell` copies the pointers out of it into its own table, so a
	///                 temporary is fine.
	/// @param board    Board capability descriptor; the real Deluge unless a spec says otherwise.
	/// @param profile  The matching board profile.
	explicit UiHost(const deluge::ui::shell::SceneRegistry& registry,
	                const DelugeBoard& board = deluge::ui::shell::kDelugeBoard,
	                const deluge::ui::shell::BoardProfile& profile = deluge::ui::shell::deluge_profile());
	UiHost(const UiHost&) = delete;
	UiHost& operator=(const UiHost&) = delete;
	UiHost(UiHost&&) = delete;
	UiHost& operator=(UiHost&&) = delete;
	~UiHost() = default;

	/// @brief The shell; the input lowering, the services and the stack are reached through here.
	[[nodiscard]] deluge::ui::shell::Shell& shell() { return shell_; }
	/// @brief The surfaces the shell renders through.
	[[nodiscard]] deluge::ui::shell::BoardSurfaceSet& surfaces() { return surfaces_; }
	/// @copydoc surfaces()
	[[nodiscard]] const deluge::ui::shell::BoardSurfaceSet& surfaces() const { return surfaces_; }
	/// @brief The config the shell was built from; `edges_per_detent` is read back out of it.
	[[nodiscard]] const deluge::ui::shell::ShellConfig& config() const { return config_; }

	/// @brief The shell's clock, in milliseconds (`UiClock`), for every hook that has to stamp one, and for host code
	///        that reads a scene's clock-driven state between ticks. A wall clock is forbidden inside `src/ui/**`
	///        (`shell-no-clock`); supplying one is what a host is for.
	/// @return Milliseconds since start, wrapping every ~49.7 days. The shell's own arithmetic is unsigned differences
	///         throughout, so the wrap costs one interval, not correctness.
	[[nodiscard]] uint32_t now_ms() const;
	/// @brief The clock an encoder's acceleration is timed on: the scheduler's seconds (`getSystemTime()`), as `main`'s
	///        `ContinuousEncoder::calcNextKnobSpeed` read them, in milliseconds (`UiContext::acceleration_clock_ms`).
	///        The gold knobs are timed by the board instead.
	/// @return Milliseconds since the scheduler started; 0 before it has.
	[[nodiscard]] static uint32_t acceleration_clock_ms();

	/// @brief A MIDI learn offer (a note-on, CC, program change or pitch bend from @p from) as the shell's event,
	/// routed
	///        through the input chain: the input-top scene, then the services, the song view's learn among them.
	/// @param channel The channel or MPE zone. @param data1 The note, CC, program or bend's low byte. @param data2 The
	///        velocity, value or bend's high byte (0 for a program change).
	/// @return Whether a scene or service took it; when none did, the caller's own learn answers it.
	bool route_midi_learn(deluge::ui::shell::UiEvent::Kind kind, deluge::midi::GroupRef from, int32_t channel,
	                      int32_t data1, int32_t data2);

	/// @brief Run one shell tick for @p owner: the screensaver's inhibitors, the acceleration clock, the notice queue
	///        while @p owner is the current host, then `Shell::tick`.
	/// @param now_ms The clock now.
	/// @param owner The host ticking, or none between songs. The shell shows the notices while it is the current host.
	void tick(uint32_t now_ms, std::optional<Host> owner);
	/// @brief Whether a tick is running now; a stack reset from inside one would pull the stack from under it.
	[[nodiscard]] bool ticking() const { return ticking_; }

	/// @brief The root view, while a root scene is at the bottom of the stack; none between songs.
	[[nodiscard]] std::optional<Host> root_host() const;
	/// @brief Name the guest that opens over the root; it does so as it opens.
	void set_guest(deluge::gui::ui::ShellHostUI* guest) { guest_ = guest; }
	/// @brief The host on top: the guest while it is open over the root, else the root view; none between songs.
	[[nodiscard]] std::optional<Host> current_host() const;
	/// @return The kind of the stack's root scene; none with no root scene up.
	[[nodiscard]] std::optional<deluge::ui::shell::SceneKind> root_kind() const;
	/// @return Whether @p kind names a root scene the stack's table holds.
	[[nodiscard]] bool has_root_scene(deluge::ui::shell::SceneKind kind) const;
	/// @brief Make the scene of @p kind the stack's root, with no view opening.
	/// @param kind    The root scene's kind.
	/// @param beneath Whether it goes in under the scenes over the old root; otherwise those go, the notices and the
	///                popup layer aside. The same root again keeps its scene.
	void seat_root(deluge::ui::shell::SceneKind kind, bool beneath);
	/// @brief The scenes go down for a song load: the slicer's open sample and audition with them, and the load's
	///        window is all that is left up.
	void take_down_scenes();
	/// @brief End every held pad's press now, through the scene that heard it: its release lowered and routed at once.
	///        A song load does this before it takes the scenes down, while the song they play is alive.
	void release_held_pads();
	/// @brief Whether a root view's ticks draw the scenes the notices show (`Shell::set_draws_notice_popups`), and any
	///        tick the notification banner (`Shell::set_draws_notification`); the guest's draw its other notices
	///        always. A spec that compares the popups apart from the frames sets false.
	void set_root_notice_popups_drawn(bool drawn) { root_notice_popups_drawn_ = drawn; }
	/// @brief Draw the notices' scenes as @p owner's frames do (`set_root_notice_popups_drawn`): each tick, and as the
	///        guest closes onto the root, whose frames follow before its next tick.
	void draw_notice_popups_for(std::optional<Host> owner);
	/// @brief Show the notices while no host is current (a song swap): the shell draws only its notice scenes over the
	///        main panel's last frame (`Shell::tick_notices`), and the frame goes straight to the panel.
	void show_notices_with_no_ui();
	/// @brief Ask for the next tick at the shell's own deadline, while @p owner is the current host.
	///
	/// The wake runs the current host's tick, so a wake asked for while another is current would deliver this tick to a
	/// stranger. Called right after `tick`, because `Shell::next_wake()` is only authoritative immediately after a tick
	/// recomputed it. A `std::nullopt` deadline asks for nothing ("sleep until the next input"), except while the
	/// lowering holds the SD-routine lock, whose deferred queue waits on a fact no scene can name, so the shell keeps
	/// polling. A slicer load out polls too (`kShellSlicerPollMs`).
	/// @param now_ms The clock the tick just ran on. @param owner The host that ran it.
	void rearm(uint32_t now_ms, Host owner);

	/// @brief Feed one decoded board event, stamped with `now_ms()`, after taking up the device's hold time.
	void feed(const DelugeInputEvent& ev);

	/// @brief Run @p use on the context of an event a root hands a scene by name, outside the shell's routing (the
	///        automation view's arranger context on the arranger's sidebar pads): what the board holds, as the lowering
	///        has it, and the clock now.
	/// @return What @p use returns.
	// TODO(c++26): take std::function_ref<deluge::ui::shell::Result(const deluge::ui::shell::UiContext&)> once the
	// device's libstdc++ provides it (arm-none-eabi GCC 16; 15.2.1 does not).
	template <typename Use>
	decltype(auto) with_board_context(Use&& use) {
		const deluge::ui::shell::InputLowering& lowering = shell_.lowering();
		const deluge::ui::shell::UiContext ctx{.held = lowering.held(),
		                                       .held_pads = lowering.held_pads(),
		                                       .shift = lowering.shift(),
		                                       .sticky = lowering.sticky(),
		                                       .now_ms = now_ms(),
		                                       .profile = lowering.profile()};
		return std::forward<Use>(use)(ctx);
	}

private:
	/// @brief Log the boot's BOOT-FIRST-FRAME once the main panel has had its first frame.
	void log_first_frame();

	/// The milliseconds `now_ms()` counts from the audio sample counter; a reading moves it on, hence `mutable`.
	mutable UiClock clock_;
	/// Declared before `shell_`, which copies it.
	deluge::ui::shell::ShellConfig config_{.lowering = {.edges_per_detent = deluge::ui::shell::kDelugeEdgesPerDetent},
	                                       .frame_ms = deluge::ui::shell::kGraphicsRoutineMs};
	deluge::ui::shell::BoardSurfaceSet surfaces_;
	deluge::ui::shell::Shell shell_;
	deluge::gui::ui::ShellHostUI* guest_ = nullptr;
	bool ticking_ = false;
	bool first_frame_logged_ = false;
	bool root_notice_popups_drawn_ = true; ///< `set_root_notice_popups_drawn`.
};

/// @brief The firmware's one UI host, built over the scenes' registry and the Deluge board.
[[nodiscard]] UiHost& ui_host();

/// @name The wake
/// The current host's next tick, which the ui tick job runs when it is due, on the audio sample clock `UiClock` counts.
/// @{
/// @brief Ask for a tick a millisecond from now (`kUiMinRearmMs`).
///
/// For every path that changes the shell's state from *outside* a tick: `Shell::next_wake()` is stale there, so the
/// only correct answer is "soon". Waking earlier than necessary costs one tick; not waking at all freezes the shell
/// until something else happens to.
void arm_tick_soon();
/// @return When the wake is due, in milliseconds on the clock that read @p now_ms; none to wait for input.
[[nodiscard]] std::optional<uint32_t> wake_at(uint32_t now_ms);
/// @return The audio sample the wake falls due after, for a spec that steps that clock; none for no wake.
[[nodiscard]] std::optional<uint32_t> wake_sample();
/// @return The delay the wake was asked for, in milliseconds from its asking; none for no wake.
[[nodiscard]] std::optional<int32_t> wake_in();
/// @brief Spend the wake if it is due: the audio sample clock is past it.
/// @return Whether it was due.
[[nodiscard]] bool take_due_wake();
/// @brief Forget the wake: a host opened or closed, and the one current now asks for its own.
void cancel_wake();
/// @brief What asking for a wake asks of the scheduler, given the delay in milliseconds, so the job runs; null where a
///        spec ticks its hosts by hand.
void set_wake_request(void (*request)(uint32_t in_ms));
/// @}

/// @brief A pad's velocity as a scene reads it: the strike's own, or `USE_DEFAULT_VELOCITY` left whole so the
///        instrument's default velocity sounds.
[[nodiscard]] constexpr uint8_t pad_velocity(int32_t velocity) {
	return velocity == USE_DEFAULT_VELOCITY ? static_cast<uint8_t>(USE_DEFAULT_VELOCITY)
	                                        : static_cast<uint8_t>(std::clamp<int32_t>(velocity, 0, 127));
}

/// @brief The pad at (@p x, @p y) pressed at @p velocity, or let go at 0, as one `UiEvent`.
[[nodiscard]] constexpr deluge::ui::shell::UiEvent pad_event(int32_t x, int32_t y, int32_t velocity) {
	return deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Pad,
	                                  .x = static_cast<uint8_t>(x),
	                                  .y = static_cast<uint8_t>(y),
	                                  .velocity = pad_velocity(velocity),
	                                  .on = velocity != 0};
}

/// @brief The pad at (@p x, @p y) pressed at @p velocity, or let go at 0, to the root scene alone, now: a release of a
///        pad that sounded a note ends it (`Shell::release_live_pad`), a press the root plays a note on sounds it
///        (`Shell::route_live_pad`), and any other goes through the root's own claims (`Shell::route_to_root`). For a
///        pad another host hands the root, or one a root just opened is to take as its own.
void pad_to_root(int32_t x, int32_t y, int32_t velocity);

/// @brief What a user's write to a lane does while the lane records: with SHIFT held or latched on the shell, it
///        deletes the lane's automation. Every user write the host makes (a knob, a menu, a learned or followed MIDI
///        knob, an expression, the automation editor, a performance pad) reads it at the write, as each read SHIFT
///        there in `main`.
[[nodiscard]] deluge::project::WhileRecording user_write_while_recording();

} // namespace deluge::app
