module;
#include "libdeluge/control_surface.h"

export module deluge.ui.shell.input_lowering;
import std.compat;
import deluge.base.containers.fixed_vector;
import deluge.ui.widgets.core.encoder_acceleration;
import deluge.ui.widgets.core.frame_context;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.repaint_gate;
export import deluge.ui.shell.profile;
export import deluge.ui.shell.scene;

export namespace deluge::ui::shell {

/// @brief The timing and feature facts the lowering needs, all of them settings the firmware
///        reads out of flash rather than constants.
///
/// The defaults are the legacy defaults, converted to milliseconds: `FlashStorage::holdTime` is
/// `defaultHoldTime (2) * kSampleRate / 20` audio samples (`resetSettings` in `storage/flash_storage.cpp`),
/// which is 100 ms at 44.1 kHz; `kShortPressTime` is `kSampleRate / 2`
/// (`definitions_cxx.hpp`), 500 ms. A detent's edges are a board fact: the Deluge's encoders give four per detent
/// (`kDelugeEdgesPerDetent`); the default, two, is the unit the shell's specs turn in.
struct LoweringConfig {
	/// A press shorter than this counts as a tap for the sticky-shift rule.
	uint16_t hold_time_ms = kDefaultHoldTimeMs;
	/// A press shorter than this counts as short for `was_short_press()`.
	uint16_t short_press_ms = 500;
	/// Quadrature edges per detent click on a `EncoderKind::Detented` encoder; 0 is read as 1.
	///
	/// The board confirms each edge one edge late, so the first click takes one edge fewer than this, continuing
	/// takes this many, and a reversal takes half (the pending edge is retraced before reverse edges confirm). A
	/// partial reverse turn cancels on returning to the detent, without undoing the click it reported. Whole cycles
	/// are therefore whole detents in either direction.
	uint8_t edges_per_detent = 2;
	/// Whether a tap on shift latches it (the `ShiftIsSticky` runtime feature). Settable after
	/// construction through `set_shift_is_sticky`, because the settings menu toggles it live.
	bool shift_is_sticky = false;
};

/// @brief The one object between the board's raw input and the shell's `UiEvent`s.
///
/// It owns every piece of input state: which buttons and pads are down, when each press began, whether a press has been
/// consumed, the sticky-shift latch, and each encoder's partial detent.
/// From that it produces two things per tick: the `UiEvent` queue (`next()`) and the toolkit's `ui::InputSnapshot`
/// (`snapshot()`).
///
/// # The tick
///
/// `begin_tick(now_ms)` -> feed events -> `end_tick()` -> drain `next()` -> render. `begin_tick`
/// clears the per-tick state (detent sums, the pad event buffer, the press edges) and calls
/// `ui::FrameContext::begin_tick` so claims never survive a tick; `end_tick` assembles the snapshot
/// the frames read. The queue is deliberately *not* cleared by `begin_tick`: it is a FIFO drained
/// by `next()`, so an event that arrived while the shell was busy is still delivered on a later
/// tick.
///
/// # Widget-owned shapes
///
/// Five encoder turns (`Select`, `GoldUpper`, `GoldLower`, `Horizontal`, `Vertical`), the select
/// encoder's own push (`EncoderButton{SelectEnc}`) and `Button{Back}` are the inputs the toolkit's
/// widgets can own (`is_widget_owned_shape`): a widget claims them while it is being drawn. They
/// come out of `next()` in arrival order with everything else, and they reach the snapshot like
/// every other input, so `f.turn()`, `f.select_pressed()` and `f.back_pressed()` read them. The
/// shell asks the scene that takes the input whether its widgets own each one (`Scene::owns`):
/// what they own stays in the snapshot for the render and is not routed; what they do not is
/// `withdraw()`n from the snapshot and routed, so no event is consumed twice and none waits for
/// the render to be delivered.
///
/// # The gold knobs act on every turn
///
/// An `EncoderKind::Accelerating` encoder lowers every turn, as `interpretEncoders` does on main
/// (`origin/main:src/deluge/hid/encoder_input.cpp`): its wiggle test compares the turn against
/// `modEncoderInitialTurnDirection`, which nothing sets to anything but 0, so no turn is written off.
///
/// # What is dropped
///
/// A matrix cell mapped to `ButtonId::None`, a matrix coordinate at or past
/// `BoardProfile::button_cols`/`button_rows`, an encoder index past
/// `BoardProfile::encoder_by_index`, and a pad coordinate outside `ui::PadMask`'s 32x32 bounds are
/// all discarded without touching any state -- a board that reports something its profile does not
/// describe is not a reason to write off the end of a table.
///
/// @note No heap, no globals: every queue is a fixed-capacity member.
class InputLowering {
public:
	/// @brief How many lowered events the routed FIFO holds before the oldest is dropped.
	static constexpr uint8_t kQueueCapacity = 16;
	/// @brief How many board events are held while the SD routine has the lock: as many as the routed queue takes,
	/// which
	///        the release replays them into.
	static constexpr uint8_t kDeferredCapacity = kQueueCapacity;
	/// @brief How many pad events one tick's snapshot can carry.
	///
	/// A 33rd pad event in one tick is missing from `snapshot().pads` but still reaches
	/// `held_pads()` and `next()`, so only a widget reading the tick's edges loses it. Every pad on
	/// the Deluge's grid would have to change state in a single tick to reach that.
	static constexpr uint8_t kPadEventCapacity = 32;
	/// @brief How many Select turns one tick's snapshot keeps apart; a later one folds into the last.
	static constexpr uint8_t kTurnCapacity = 16;

	/// @brief Build a lowering for one board.
	/// @param profile The board's tables. Copied in -- a `BoardProfile` is a handful of spans over
	///                board-owned storage, so copying it costs nothing and removes any question of
	///                the caller's temporary outliving the lowering.
	/// @param config  Timing and feature settings; the defaults are the legacy defaults.
	explicit InputLowering(const BoardProfile& profile, LoweringConfig config = {});

	/// @name Feeding input
	/// @{
	/// @brief Lower one event from `deluge_control_poll_event`.
	///
	/// `DELUGE_EVENT_PAD`, `DELUGE_EVENT_BUTTON` and `DELUGE_EVENT_NO_PRESSES` are the device's three shapes.
	/// `DELUGE_EVENT_ENCODER` never arrives on this channel on the Deluge (its encoders come as timed edges,
	/// `on_encoder_edges`) but the host injector uses it; its `x` is the encoder index and its `value` is a signed
	/// count of A-pin *edges*, the same unit `deluge_encoder_take_quadrature_edges` reports, so it is handed straight
	/// to the encoder path.
	/// @param ev     The event.
	/// @param now_ms The wall clock at which it arrived.
	void on_board_event(const DelugeInputEvent& ev, uint32_t now_ms);
	/// @brief Lower a pad the host feeds with a reason the board event cannot carry
	/// (`UiEvent::shortcut_without_shift`):
	///        otherwise exactly `on_board_event` with a `DELUGE_EVENT_PAD`, deferred while `sd_busy` and dropped while
	///        input is locked.
	void on_host_pad(uint8_t x, uint8_t y, uint8_t velocity, bool shortcut_without_shift, uint32_t now_ms);
	/// @brief Lower the A-pin edges one encoder has accumulated -- the device path
	///        (`deluge_encoder_take_quadrature_edges`, folded in by `origin/main:src/deluge/hid/encoder_input.cpp`'s
	///        `interpretEncoders`).
	///
	/// @note While `sd_busy()` the edges are held with the board's events and handed over when it is released, in
	///       arrival order: legacy's encoders kept counting while a card routine ran and were acted on after it. A run
	///       of one encoder's edges is held as one entry. `input_locked()` drops them, matching the stem-export
	///       bail-out at `origin/main:src/deluge/hid/encoder_input.cpp`'s `interpretEncoders`.
	/// @param index  The board's encoder index, looked up in `BoardProfile::encoder_by_index`.
	/// @param edges  Signed A-pin edge count since the last call.
	/// @param now_ms The wall clock.
	/// @param time_us When the board decoded them, on `getSystemTime()`'s clock in microseconds, which a Select turn
	///                carries into the snapshot's `turns`; 0 for none.
	void on_encoder_edges(uint8_t index, int8_t edges, uint32_t now_ms, uint64_t time_us = 0);
	/// @}

	/// @name The tick
	/// @{
	/// @brief Open a tick: clear the per-tick state and the frame context's claims.
	///
	/// \p now_ms is provisional. The shell opens the window on the first *feed* since the previous
	/// tick (input arrives between ticks, and this call is what clears the press edges and
	/// `had_input_this_tick`), so the clock passed here is the clock that feed arrived at, not the
	/// clock of the tick the frames will be built on. `end_tick` is what stamps the final one.
	/// @param now_ms The clock the window is being opened at.
	void begin_tick(uint32_t now_ms);
	/// @brief Close a tick: stamp \p now_ms as *the* tick's clock and assemble the
	///        `ui::InputSnapshot` the frames read.
	///
	/// The snapshot's `now_ms` and `FrameContext::tick_ms` both come from here rather than from
	/// `begin_tick`, so `f.now_ms()` -- which every widget's animation, gesture threshold and
	/// `request_repaint_after` deadline is measured against -- is the clock the frame is being
	/// built on and never a feed's arrival time one tick period earlier.
	///
	/// @note Does not re-run `FrameContext::begin_tick`: the claims are cleared and the tick
	///       counter bumped exactly once per tick, by `begin_tick`.
	/// @param now_ms This tick's wall clock.
	void end_tick(uint32_t now_ms);
	/// @}

	/// @name Draining
	/// @{
	/// @brief Take the next routed event.
	/// @param out Filled in with the event when one is available.
	/// @return False when the queue is empty (\p out is untouched).
	bool next(UiEvent& out);
	/// @brief Was the event `next()` last returned fed before `end_tick()` assembled the snapshot?
	///
	/// An event fed while the tick routes (application code feeding from inside a handler) is not
	/// in this tick's snapshot, so no widget can read it this tick.
	/// @return True when the last event is part of the snapshot.
	[[nodiscard]] constexpr bool last_in_snapshot() const { return last_in_snapshot_; }
	/// @brief Is an event still queued?
	/// @return True while `next()` would return one.
	[[nodiscard]] constexpr bool has_queued() const { return queue_count_ > 0; }
	/// @brief Leave \p e, just taken from `next()`, and every event still queued for the next tick.
	///
	/// They are taken back out of this tick's snapshot and put into the next one when its window
	/// opens, so each is read by exactly one tick's frames, in the order it arrived.
	/// @param e The event `next()` last returned.
	void defer_rest(const UiEvent& e);
	/// @brief Take \p e back out of the snapshot the frames read, because it is being routed.
	///
	/// An encoder turn subtracts its delta from the snapshot's sum for that encoder; a Select or
	/// Back edge clears that edge. Anything else is left alone.
	/// @param e An event `next()` returned while `last_in_snapshot()` was true.
	void withdraw(const UiEvent& e);
	/// @}

	/// @name Input state
	/// @{
	/// @brief Which buttons are down right now.
	[[nodiscard]] constexpr const ButtonSet& held() const { return presses_.held; }
	/// @brief Which pads are down right now, in absolute grid coordinates.
	[[nodiscard]] constexpr const widgets::core::PadMask& held_pads() const { return held_pads_; }
	/// @brief Is shift active, physically held or latched?
	[[nodiscard]] constexpr bool shift() const { return shift_pressed_ || shift_stuck_; }
	/// @brief Is the sticky-shift latch engaged?
	[[nodiscard]] constexpr bool sticky() const { return shift_stuck_; }
	/// @brief SHIFT pressed or let go: the button's own handling, which a MIDI SHIFT command makes too.
	/// @param on Pressed rather than let go.
	/// @param now_ms The clock now.
	void toggle_shift(bool on, uint32_t now_ms);
	/// @brief Drop the sticky-shift latch and the pressed flag together: the way out of a latch that nothing is going
	///        to release, since the physical button is long since up.
	void clear_shift_sticky();
	/// @brief Turn the sticky-shift feature on or off at runtime.
	///
	/// The `ShiftIsSticky` settings toggle; switched off, it drops the latch too, as a shift latched under the old
	/// setting would otherwise stay on with nothing left to clear it.
	/// @param sticky The new setting.
	void set_shift_is_sticky(bool sticky);
	/// @brief Take up a new sticky-shift setting and leave the latch as it is: a reset changes the setting under the
	///        shift machine, which reads it at the next release, and leaves a latch made before as it was.
	/// @param sticky The new setting.
	constexpr void adopt_shift_is_sticky(bool sticky) { cfg_.shift_is_sticky = sticky; }
	/// @brief Take up a SHIFT state with no event: held (@p pressed), and latched (@p stuck). A spec's stand-in for a
	///        SHIFT it does not press. A held SHIFT taken up releases on its next release event, and latches nothing
	///        on it; the release is timed from @p now_ms, so a quick one unlatches a latched SHIFT.
	/// @param now_ms The clock now.
	void seed_shift(bool pressed, bool stuck, uint32_t now_ms);
	/// @brief Take up @p b as held with no event: a spec's stand-in for a hold it does not press. Its press is used
	///        up; its release reaches the scene as any release does.
	/// @param b The button. @param now_ms The clock now.
	void adopt_held(ButtonId b, uint32_t now_ms);
	/// @brief Forget every held pad without a release event: the shell is starting over, and the scenes that heard
	///        those presses are gone. Unlike `clear_all_held`, nothing is emitted.
	constexpr void forget_held_pads() { held_pads_ = widgets::core::PadMask{}; }
	/// @brief Release every held pad, a release event each, through the path a real release takes; buttons stay held.
	///        What a song load does before it takes the scenes down, so each press ends through the scene that heard
	///        it while the song it plays is alive (`main`'s `MatrixDriver::noPressesHappening`).
	/// @param now_ms The clock to record the releases at.
	void release_held_pads(uint32_t now_ms);
	/// @brief Record a pad the shell handed to the root at the press (`Shell::route_live_pad`): its level, and the
	///        sticky-shift rule a pad press applies (`on_pad`), with no event queued and no tick window opened.
	void note_live_pad(uint8_t x, uint8_t y, uint8_t velocity);
	/// @brief Record a button a UI over the root handed straight to it (`Shell::route_to_root`): held from its press
	///        (used up, as the root took it) to its release, with no event queued, so the root reads it held as the
	///        hardware has it.
	void note_routed_button(ButtonId b, bool on, uint32_t now_ms);
	/// @brief Drop what was lowered and not yet routed: the queue, the events carried to the next tick, and this
	///        tick's detent sums, edges and pads. The held buttons and pads, the shift machine and each encoder's
	///        partial detent stay, as a physical encoder's remainder does. Of the events held back while the card is
	///        busy, the releases stay -- they are not lowered yet, and a release is what lets go of its button -- and
	///        the presses and turns go, as the UI they were for has.
	void discard_pending();
	/// @brief Is the sticky-shift feature enabled?
	[[nodiscard]] constexpr bool shift_is_sticky() const { return cfg_.shift_is_sticky; }
	/// @brief Set the tap threshold at runtime, in milliseconds.
	///
	/// The port of `FlashStorage::holdTime` (`storage/flash_storage.h`), read on every shift release, which the
	/// settings menu writes (`HoldTime::writeCurrentValue` in
	/// `origin/main:src/deluge/gui/menu_item/defaults/hold_time.h`). `LoweringConfig::hold_time_ms` is otherwise a
	/// construction-time field, and a host that is a static-init global cannot read flash at construction -- so without
	/// this the shell's threshold is stuck at its 100 ms default while the user's is anywhere from 50 ms to 1 s, and a
	/// sticky-shift tap that legacy latches this one does not. This is the sibling of `set_shift_is_sticky` above and
	/// the same argument.
	///
	/// @note Not a `LoweringConfig` setter in general. These two fields are settings; the other
	///       two are not -- `short_press_ms` is legacy's `kShortPressTime` constant
	///       (`definitions_cxx.hpp`) and `edges_per_detent` is a board fact.
	/// @param ms The new threshold. Legacy's own range is 50..1000 ms
	///           (`defaultHoldTime` 1..20, clamped at `storage/flash_storage.cpp`, times
	///           `kSampleRate / 20` samples); nothing here enforces it, since a host converting
	///           from samples is the only caller.
	constexpr void set_hold_time_ms(uint16_t ms) { cfg_.hold_time_ms = ms; }
	/// @brief The tap threshold in force.
	[[nodiscard]] constexpr uint16_t hold_time_ms() const { return cfg_.hold_time_ms; }
	/// @brief Has \p b's current press already been consumed?
	///
	/// The generalisation of the legacy `recordButtonPressUsedUp` / `selectButtonPressUsedUp`
	/// pair (`origin/main:src/deluge/hid/buttons.cpp`): one bit per button, cleared when the button goes down.
	/// @param b The button.
	/// @return True if something has claimed the press.
	[[nodiscard]] constexpr bool press_used_up(ButtonId b) const { return presses_.press_used_up(b); }
	/// @brief Choose the Select edge this tick's snapshot carries: the press, or the release.
	///
	/// Legacy's sound editor acts on Select's **release**, and only when the press was not used up and no blocking UI
	/// mode is on (`SoundEditor::buttonAction`, `origin/main:src/deluge/gui/ui/sound_editor.cpp`); every other UI acts
	/// on the press. Which mode is on is the scene's to say (`Scene::select_release_blocked`). The shell calls this
	/// before rendering, for the scene that takes this tick's input.
	/// @param on      True for the release edge, false for the press edge.
	/// @param blocked With @p on: the scene is in a mode that refuses the release, so it carries no edge.
	constexpr void select_on_release(bool on, bool blocked = false) {
		// The used-up bit is read again here, not only when the release is fed: routing this tick's press can take
		// the input away and give it back, which uses the press up after its release was already fed.
		snap_.select_pressed =
		    on ? select_release_edge_ && !blocked && !presses_.used_up.has(ButtonId::SelectEnc) : select_edge_;
	}
	/// @brief Mark \p b's current press consumed, so its release does not act as well.
	///
	/// @note The bit belongs to the button whose *release* should be suppressed, which is not always the button that
	///       was pressed: legacy's single `recordButtonPressUsedUp` is written on a **Play** press (the `PLAY` arm of
	///       `buttonAction` in `origin/main:src/deluge/hid/buttons.cpp`) to stop the following Record release acting,
	///       so that caller must pass `ButtonId::Record`, not `ButtonId::Play`.
	/// @param b The button whose current press is consumed.
	constexpr void mark_press_used_up(ButtonId b) { presses_.used_up.set(b, true); }
	/// @brief When \p b's current press began.
	/// @param b The button.
	/// @return The `now_ms` of the press, or 0 if \p b is not held.
	[[nodiscard]] constexpr uint32_t held_since(ButtonId b) const { return presses_.held_since(b); }
	/// @brief The presses this lowering records, for the contexts the shell builds.
	[[nodiscard]] constexpr const ButtonPresses& presses() const { return presses_; }
	/// @brief Was \p b's most recent press shorter than `LoweringConfig::short_press_ms`?
	///
	/// The legacy record-release test (`buttonAction` in `origin/main:src/deluge/hid/buttons.cpp`), which reads the
	/// press time *after*
	/// the release, so this deliberately does not require \p b to still be held.
	/// @param b      The button.
	/// @param now_ms The clock to measure against.
	/// @return True if the press began less than `short_press_ms` ago; false for a button that has
	///         never been pressed, which a bare timestamp compare would otherwise call a short
	///         press for the first `short_press_ms` after construction.
	bool was_short_press(ButtonId b, uint32_t now_ms) const;
	/// @brief When \p b's most recent press began, held or released.
	///
	/// A release is the release of this press; a caller that took the press itself compares the stamp it kept, so a
	/// release whose press went elsewhere is told apart.
	/// @param b The button.
	/// @return The `now_ms` of that press; empty for a button never pressed.
	std::optional<uint32_t> last_press_ms(ButtonId b) const;
	/// @brief Did anything the lowering accepted arrive this tick?
	///
	/// What the shell passes to `ui::RepaintGate::needs_frame`'s `had_input`.
	[[nodiscard]] constexpr bool had_input_this_tick() const { return had_input_; }
	/// @brief The board tables this lowering was built with.
	[[nodiscard]] constexpr const BoardProfile& profile() const { return profile_; }
	/// @}

	/// @name The toolkit's view
	/// @{
	/// @brief This tick's input as the widgets see it, assembled by `end_tick()`.
	///
	/// @warning Only valid between `end_tick()` and the next `begin_tick()`. Read mid-tick it
	///          carries the *previous* tick's scalars over a `pads` span into a buffer that is
	///          being refilled in place -- `begin_tick` resets the buffer's length without zeroing
	///          it. `pads` also views this object's own storage, so the snapshot must not outlive
	///          the lowering.
	[[nodiscard]] constexpr const ui::widgets::core::InputSnapshot& snapshot() const { return snap_; }

	/// @brief The clock an encoder's acceleration is timed on, which the next `end_tick` puts in the snapshot.
	/// @param ms The host's reading, in milliseconds (`ui::InputSnapshot::acceleration_clock_ms`).
	constexpr void set_acceleration_clock_ms(uint32_t ms) { acceleration_clock_ms_ = ms; }
	/// @return The last reading given.
	[[nodiscard]] constexpr uint32_t acceleration_clock_ms() const { return acceleration_clock_ms_; }
	/// @brief The tick's one shared frame context: this snapshot, the widgets' gate, and the
	///        claims every frame built this tick records into.
	///
	/// There is exactly one per tick rather than one per surface, because a claim is shell-wide:
	/// there is one turn detent, one pair of gold knobs, one select encoder and one back button
	/// per tick however many surfaces exist, so a claim made deep inside one surface's frame tree
	/// has to land where the shell's ownership audit reads it back.
	constexpr ui::widgets::core::FrameContext& ctx() { return ctx_; }
	/// @brief The gate a widget arms through `f.gate()`.
	///
	/// @note The shell evaluates `needs_frame()` on this once per tick and folds the answer into
	///       every surface's own gate check, rather than trying to attribute one widget's
	///       animation to the surface it happened to be drawn on. Nothing else may consume it.
	constexpr ui::widgets::core::RepaintGate& widgets_gate() { return widgets_gate_; }
	/// @}

	/// @name Deferral and locking
	/// @{
	/// @brief Take or release the SD-routine lock.
	///
	/// While set, `on_board_event`, `on_host_pad` and `on_encoder_edges` queue instead of lowering; releasing it
	/// replays the queue in arrival order, each event with the clock it arrived at. `DELUGE_EVENT_NO_PRESSES` is
	/// deferred like everything else rather than dropped -- dropping it strands whatever the
	/// firmware still believes is held (issue #3168; main's `readButtonsAndPads` in `origin/main:src/deluge/deluge.cpp`
	/// handles it).
	///
	/// @note Dropping the oldest can separate a press from its release, so a scene that pairs the
	///       two may see a release for a button it never saw pressed. `held()` stays correct
	///       either way, and the alternative -- dropping the newest -- would strand the *held*
	///       state instead, which is the worse failure.
	/// @param busy True to take the lock.
	void set_sd_busy(bool busy);
	/// @brief Is the SD-routine lock taken?
	[[nodiscard]] constexpr bool sd_busy() const { return sd_busy_; }
	/// @brief How many deferred events have been dropped to make room for newer ones.
	[[nodiscard]] constexpr uint32_t deferred_dropped() const { return deferred_dropped_; }
	/// @brief Take or release the input lock (stem export, song load).
	///
	/// Everything is dropped while it is set except `DELUGE_EVENT_NO_PRESSES`, which still runs:
	/// the release path must not be the thing a lock strands.
	/// @param locked True to take the lock.
	constexpr void set_input_lock(bool locked) { input_locked_ = locked; }
	/// @brief Is the input lock taken?
	[[nodiscard]] constexpr bool input_locked() const { return input_locked_; }
	/// @brief Whether a stem export runs: pads and encoders are dropped meanwhile, buttons are not (BACK cancels it).
	/// @param exporting True while it runs.
	constexpr void set_exporting(bool exporting) { exporting_ = exporting; }
	/// @brief How many routed events have been dropped because nothing drained the FIFO.
	///
	/// Should stay at zero; a non-zero count means the shell missed ticks.
	[[nodiscard]] constexpr uint32_t queue_dropped() const { return queue_dropped_; }
	/// @brief Release everything held: a synthetic release per held button and pad, then
	///        `AllReleased`.
	///
	/// The safety net behind `DELUGE_EVENT_NO_PRESSES` (`MatrixDriver::noPressesHappening`,
	/// `origin/main:src/deluge/hid/matrix/matrix_driver.cpp`; `origin/main:src/deluge/hid/buttons.cpp`). The synthetic
	/// releases run through the same path a real release takes, so the sticky-shift rule sees a released shift exactly
	/// as it would have, and each lands in whichever queue that event would normally have gone to.
	/// @param now_ms The clock to record the releases at.
	void clear_all_held(uint32_t now_ms);
	/// @}

	/// @brief The gold-knob acceleration multiplier for one turn: `main`'s `ContinuousEncoder::calcNextKnobSpeed`
	///        (`origin/main:src/deluge/hid/encoders.cpp`), through the same `ui::EncoderAcceleration` legacy uses, one
	///        per encoder role.
	///
	/// Speed builds while the knob keeps turning the same way and resets when the direction changes or the knob
	/// pauses past the threshold. Only the sign of \p delta counts, and a turn in the same millisecond as the last
	/// leaves the speed as it was.
	/// @param role   Which encoder turned.
	/// @param delta  The signed turn.
	/// @param now_ms The wall clock.
	/// @return A multiplier in [1.0, 3.0].
	double calc_next_knob_speed(widgets::core::EncoderRole role, int8_t delta, uint32_t now_ms);

	/// @brief Start encoder @p role's speed again from rest, as a centre hold does (main #5391's
	///        `ContinuousEncoder::holdAtCenter`).
	void reset_knob_acceleration(widgets::core::EncoderRole role);

private:
	/// @brief One board event waiting out the SD routine, with the clock it arrived at.
	struct DeferredEvent {
		DelugeInputEvent ev{};
		uint32_t now_ms = 0;
		bool shortcut_without_shift = false;
		uint64_t time_us = 0; ///< an encoder's edges: when the last of them arrived
	};

	void dispatch(const DelugeInputEvent& ev, uint32_t now_ms, bool shortcut_without_shift = false,
	              uint64_t time_us = 0);
	void defer(const DelugeInputEvent& ev, uint32_t now_ms, bool shortcut_without_shift = false, uint64_t time_us = 0);
	/// @brief Turn one board encoder event's edge count into detents and emit a `UiEvent`.
	///
	/// @warning **`edges` is an `int8_t` and `dispatch` narrows into it with no clamp** --
	///          `apply_encoder_edges(ev.x, static_cast<int8_t>(ev.value), time_us)`
	///          in `dispatch`, where `DelugeInputEvent::value` is an `int16_t`. A
	///          `DetentedEncoder` reports `edges_per_detent` (2) edges per click, so **an event
	///          carrying more than 63 detents wraps negative**: 120 detents is 240 edges, which
	///          narrows to -16. Measured: a slice count of 136 became 0 and a 100-detent vertical
	///          turn arrived as -28, which is why every multi-turn gesture in
	///          `tests/integration/ui/scenes/slicer_scene_spec.cpp` is split into <= 63-detent turns.
	///
	///          **Legacy saturates where this wraps, and does so on the far side of the detent
	///          division.** `interpretEncoders` (`origin/main:src/deluge/hid/encoder_input.cpp`) takes whole detents
	///          from the encoder (`int32_t detentDelta = fe.take()`) and then makes two different choices, in a
	///          comment that says so: tempo and select get
	///          `static_cast<int8_t>(std::clamp(detentDelta, -128, 127))`, while horizontal and vertical are handed the
	///          **full `int32_t`** (the `horizontalEncoderAction` and `verticalEncoderAction` calls) "for natural
	///          acceleration". So legacy's worst case is a saturated turn; this one's is a reversed turn, and its
	///          `UiEvent::delta` cannot express more than 127 detents at all.
	///
	///          Widening it is not local: it touches the board-event boundary (`DelugeInputEvent`),
	///          `saturating_add` (in `input_lowering.cpp`, which already caps `tick_delta_` at
	///          `int8_t` -- the file's existing answer to this class of problem), and
	///          `UiEvent::delta`. Reachable on hardware only by a spin fast enough to deliver 64
	///          detents between two dispatches.
	/// @param index  The board's encoder index, resolved through `BoardProfile::encoder_by_index`.
	/// @param edges  Signed quadrature edges since the last event; see the warning.
	/// @param time_us When the board decoded them; 0 for none.
	void apply_encoder_edges(uint8_t index, int8_t edges, uint64_t time_us = 0);
	/// @brief Add a Select turn to the tick's `turns`, folding it into the last when they are full.
	void add_turn(int8_t detents, uint64_t time_us);
	/// @brief Take a routed Select turn of @p delta out of the snapshot's `turns`: the oldest still in it, which is
	///        the one `next()` handed out.
	void withdraw_first_turn(int8_t delta);
	/// @brief Take a deferred Select turn of @p delta out of the snapshot's `turns`: the newest still in it.
	void withdraw_last_turn(int8_t delta);
	/// @brief Point the snapshot's `turns` at what is left of @ref turns_.
	void sync_snapshot_turns();
	/// @brief `withdraw` without the `turns` bookkeeping, which its two callers do from opposite ends.
	void withdraw_sums(const UiEvent& e);
	void on_pad(uint8_t x, uint8_t y, uint8_t velocity, bool shortcut_without_shift = false);
	void on_matrix(uint8_t x, uint8_t y, bool on, uint32_t now_ms);
	void on_button(ButtonId b, bool on, uint32_t now_ms);
	void emit(const UiEvent& e);
	void push_out(const UiEvent& e);

	static constexpr size_t kButtonCount = static_cast<size_t>(ButtonId::Count);
	static constexpr size_t kEncoderCount = static_cast<size_t>(widgets::core::EncoderRole::Count);

	BoardProfile profile_;
	LoweringConfig cfg_;

	/// @name Button and pad state
	/// @{
	ButtonPresses presses_;  ///< Which buttons are down, which presses are consumed, and when each began.
	ButtonSet ever_pressed_; ///< Whether `presses_.pressed_at` has ever been written, for `was_short_press`.
	widgets::core::PadMask held_pads_{};
	bool shift_pressed_ = false;
	bool shift_stuck_ = false;
	bool consider_shift_release_for_sticky_ = false;
	uint32_t shift_pressed_at_ = 0;
	/// @}

	/// @name Encoder state
	/// @{
	int32_t edge_accumulator_[kEncoderCount]{};      ///< Partial detents, carried between ticks.
	std::array<int8_t, kEncoderCount> last_click_{}; ///< Each detented encoder's last click: +1, -1, or 0 for none yet.
	int8_t tick_delta_[kEncoderCount]{};             ///< What each encoder contributed to this tick.
	uint32_t acceleration_clock_ms_ = 0;             ///< See set_acceleration_clock_ms().
	ui::widgets::core::EncoderAcceleration
	    knob_acceleration_[kEncoderCount]{}; ///< `ContinuousEncoder`'s acceleration, per role.
	/// @}

	/// @name Queues
	/// @{
	UiEvent queue_[kQueueCapacity]{};
	uint8_t queue_head_ = 0;
	uint8_t queue_count_ = 0;
	uint32_t queue_dropped_ = 0;
	/// Events still queued that were fed before `end_tick()` took the snapshot.
	uint8_t in_snapshot_ = 0;
	/// Queued events `defer_rest` moved to the next tick, whose snapshot `begin_tick` puts them in.
	uint8_t carried_ = 0;
	bool last_in_snapshot_ = false;
	DeferredEvent deferred_[kDeferredCapacity]{};
	uint8_t deferred_head_ = 0;
	uint8_t deferred_count_ = 0;
	uint32_t deferred_dropped_ = 0;
	/// @}

	/// @name Per-tick state, reset by `begin_tick`
	/// @{
	base::containers::FixedVector<ui::widgets::core::PadEvent, kPadEventCapacity> pad_events_;
	base::containers::FixedVector<ui::widgets::core::TimedTurn, kTurnCapacity>
	    turns_; ///< The tick's Select turns (`ui::InputSnapshot::turns`).
	/// The first of @ref turns_ still in the snapshot: the ones before it were routed (`withdraw`).
	uint8_t turns_first_ = 0;
	uint32_t now_ms_ = 0;
	bool had_input_ = false;
	bool select_edge_ = false;
	/// Select went up this tick with its press not used up and LEARN not held (`select_on_release`).
	bool select_release_edge_ = false;
	bool back_edge_ = false;
	/// @}

	bool sd_busy_ = false;
	bool input_locked_ = false;
	bool exporting_ = false; ///< `set_exporting`

	ui::widgets::core::InputSnapshot snap_{};
	ui::widgets::core::RepaintGate widgets_gate_;
	ui::widgets::core::FrameContext ctx_{snap_, widgets_gate_};
};

/// @brief Is \p b an encoder's own push rather than a plain matrix button?
///
/// Decides between `UiEvent::Kind::EncoderButton` and `UiEvent::Kind::Button`.
/// @param b The button.
/// @return True for the six `*Enc` ids.
bool is_encoder_button(ButtonId b);

/// @brief Is \p e one of the seven shapes a toolkit widget can claim?
///
/// Turns of `Select`, `GoldUpper`, `GoldLower`, `Horizontal` and `Vertical`, and the edges of the
/// select encoder's push and of `Back`.
/// @param e The event.
/// @return True for a widget-owned shape.
bool is_widget_owned_shape(const UiEvent& e);

/// @brief Does \p claims hold the bit for \p e's shape?
///
/// `Encoder{Select}` -> `turn`, `Encoder{GoldUpper}` -> `edit0`, `Encoder{GoldLower}` -> `edit1`,
/// `Encoder{Horizontal}` -> `horizontal`, `Encoder{Vertical}` -> `vertical`,
/// `EncoderButton{SelectEnc}` -> `select`, `Button{Back}` -> `back`.
/// @param claims The claim set.
/// @param e      The event.
/// @return False for a shape no widget can own.
bool claim_covers(const ui::widgets::core::InputClaims& claims, const UiEvent& e);

/// @brief Set the bit `claim_covers` reads for \p e's shape; nothing for a shape no widget can own.
/// @param claims The claim set to add to.
/// @param e      The event.
void add_claim(ui::widgets::core::InputClaims& claims, const UiEvent& e);

} // namespace deluge::ui::shell
