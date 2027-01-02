export module deluge.ui.shell.shell:screensaver;
import std.compat;
export import deluge.ui.shell.scene_stack;
export import deluge.ui.shell.service;

export namespace deluge::ui::shell {

/// @brief Pushes and pops the idle-animation scene after a configurable period with no input.
///
/// Ports the *policy* half of legacy's `hid::display::Screensaver`
/// (`origin/main:src/deluge/hid/display/screensaver.h`): when to show and hide the screensaver, not what it
/// draws. The real animation is `deluge::ui::scenes::overlay::ScreensaverScene`, which the
/// application registers under `SceneKind::Screensaver` exactly like any other scene; this service
/// only knows the kind and pushes/pops it by name, so it neither owns nor constructs one -- a spec
/// short of the real scene supplies its own stand-in at that slot.
///
/// @note `idle_ms == 0` disables the service outright, the port of legacy's `ScreensaverMode::OFF` (the OFF early-outs
///       of `Screensaver::noteActivity`, `Screensaver::timerEvent` and `Screensaver::settingsChanged` in
///       `origin/main:src/deluge/hid/display/screensaver.cpp`): `tick()` never pushes and `note_activity()` never
///       re-arms the deadline.
///
/// @note **A refused push disables the service for good.** `SceneStack::push` returns false when
///       `SceneKind::Screensaver` names no registered scene, and the idle deadline stays past for
///       ever afterwards, so retrying is an unbounded loop rather than a recoverable state. The
///       first refusal therefore latches the service off: `active()` stays false, `next_timer()`
///       reports `std::nullopt` (so `Shell::next_wake()` is not pinned to now), no further push is
///       attempted, and `push_refused()` counts the refusal for diagnostics.
///
///       **The shipped application never hits this.** `ui::scenes::scene_registry()` registers
///       `overlay::screensaver_scene()` at that kind, so the push succeeds and the latch never
///       fires -- `tests/integration/ui/scenes/screensaver_scene_spec.cpp` asserts `push_refused() == 0` end to
///       end through a real `Shell`. The latch is still the correct answer for a **profile or spec
///       that registers nothing** at that slot: the `SceneRegistry` is the application's, the shell
///       does not fill this kind in for it (see the `Shell` constructor), and several shell specs
///       build a registry with the slot empty on purpose. `push_refused()` is therefore a
///       diagnostic for a wiring mistake.
class Screensaver final : public Service {
public:
	/// @param stack   The stack this service pushes/pops `SceneKind::Screensaver` on.
	/// @param idle_ms How long the shell may sit with no `note_activity()` call before the scene
	///                 is pushed; 0 disables the service (see the class note).
	/// @param seed    Passed through to the pushed scene's `SceneId::arg` (the low 16 bits) for
	///                 the real animation's own use (`Scene::on_enter`'s parameter); this service
	///                 never reads it back itself.
	Screensaver(SceneStack& stack, uint32_t idle_ms, uint32_t seed);

	/// @brief Register that a physical control was touched: wake the screensaver if it is
	///        showing, and re-arm the idle deadline either way.
	///
	/// Ported from `Screensaver::noteActivity` (`origin/main:src/deluge/hid/display/screensaver.cpp`): the wake
	/// check runs first and unconditionally, exactly as legacy's own comment on that ordering
	/// warns ("sits on the input hot path... so a mode that somehow reached OFF... can never
	/// strand the panel"), and the deadline is re-armed afterwards regardless of whether the
	/// screensaver had been showing -- legacy's unconditional trailing `arm()` call.
	///
	/// `Shell::on_board_event`/`on_encoder_edges` call this before lowering the event, never instead of it: legacy's
	/// `readButtonsAndPadsMeasuring` calls `noteActivity()` first and then unconditionally continues into
	/// `padAction`/`buttonAction` for the very same event (`origin/main:src/deluge/deluge.cpp`; the encoder
	/// path is the same shape, `origin/main:src/deluge/hid/encoder_input.cpp`), so the press that wakes the
	/// screensaver is never swallowed by
	/// waking it.
	/// @param now_ms The wall clock the input arrived at.
	void note_activity(uint32_t now_ms);

	/// @brief Re-supply the timeout after a settings change -- the port of
	///        `Screensaver::settingsChanged` (`origin/main:src/deluge/hid/display/screensaver.cpp`).
	///
	/// Legacy re-reads `FlashStorage::screensaverMode` and `screensaverTimeoutMinutes` on every arm
	/// and every tick, so a settings change takes effect by itself; this service is handed one
	/// number at construction instead (the layer may not read `storage/`), so the change has to be
	/// pushed in. `Shell::set_screensaver_idle_ms` is the shell-level entry point and
	/// `ui/scenes/registry.h`'s boot-wiring note carries the formula the host computes.
	///
	/// Legacy's three steps, in legacy's order: wake if showing, then either disable (its
	/// `unsetTimer`) or re-arm from now (its `arm()`). Waking is unconditional and comes first, for
	/// the reason legacy's own comment gives at `note_activity` above -- a mode that reached OFF
	/// while the screensaver was up must not strand the panel.
	///
	/// @note The clock is `now_ms_`, the last `tick()`'s -- this layer has no wall clock
	///       (`shell-no-clock`), the same reason `next_timer()` measures from it. Before the first
	///       tick that is 0, which arms the deadline at `idle_ms` from the shell's origin: exactly
	///       what a boot-time supply should mean.
	/// @note A latched refusal is **not** cleared. `refused_` means the application registered no
	///       `SceneKind::Screensaver` scene, which a settings change cannot fix; retrying would
	///       restore the unbounded push-fail loop the latch exists to stop.
	/// @param idle_ms The new idle period; 0 disables the service, the port of
	///                `ScreensaverMode::OFF`.
	void set_idle_ms(uint32_t idle_ms);

	/// @brief Set the host's inhibitors -- stem export, a permanent-looking popup (`Shell::set_screensaver_inhibit`).
	/// @param inhibit Whether either holds now.
	constexpr void set_inhibit(bool inhibit) { host_inhibit_ = inhibit; }

	/// @brief The idle period in force; 0 while the service is disabled.
	[[nodiscard]] constexpr uint32_t idle_ms() const { return idle_ms_; }

	/// @brief Push the screensaver once idle and not already showing. The inhibitors are asked where legacy's
	///        `Screensaver::timerEvent` asks them (`origin/main:src/deluge/hid/display/screensaver.cpp`): when the
	///        deadline comes, which then re-arms the full timeout from now instead of showing, and at each re-check
	///        while showing, which takes the screensaver down and re-arms.
	///
	/// Inhibited by the working animation on the stack or the host's fact (`set_inhibit`). A timed or persistent
	/// popup does not inhibit, as in legacy: a stuck one would otherwise disable burn-in protection for good.
	/// @param now_ms The tick's wall clock.
	/// @param dt_ms  Unused: idle time is measured against an absolute deadline recorded by
	///               `note_activity()`/the first `tick()`, not accumulated from `dt_ms`.
	void tick(uint32_t now_ms, uint32_t dt_ms) override;

	/// @brief When the idle deadline falls; while showing, the next inhibitor re-check (`kInhibitRecheckMs`); nothing
	///        while disabled.
	std::optional<uint32_t> next_timer() const override;

	/// @brief Is the screensaver scene currently pushed?
	[[nodiscard]] constexpr bool active() const { return active_; }

	/// @brief How many times `SceneStack::push` refused `SceneKind::Screensaver`.
	/// @return 0 normally; 1 once the service has latched itself off (see the class note). It
	///         cannot exceed 1, because the latch is what stops the next attempt -- the count
	///         exists so "the screensaver never appears" is a readable diagnostic rather than
	///         silence.
	[[nodiscard]] constexpr uint32_t push_refused() const { return push_refused_; }

	/// @brief How often a showing screensaver re-checks its inhibitors -- legacy's `kInhibitRecheckMS`
	///        (`origin/main:src/deluge/hid/display/screensaver.cpp`). The scene animates on its own timer.
	static constexpr uint32_t kInhibitRecheckMs = 1000;

private:
	/// @brief The working animation is stacked, or the host's fact holds.
	bool inhibited() const;

	SceneStack& stack_;
	uint32_t idle_ms_;
	uint32_t seed_;
	/// The absolute clock the screensaver should next show at; valid only while `armed_`.
	uint32_t deadline_ms_ = 0;
	/// The clock of the last `tick()`, so `next_timer()` -- which takes no clock of its own --
	/// can report `deadline_ms_` relative to "now" the same way a scene's own timer does.
	uint32_t now_ms_ = 0;
	/// Whether `deadline_ms_` holds a real deadline yet: false only before the first `tick()` or
	/// `note_activity()` call, or whenever `idle_ms_` is 0.
	bool armed_ = false;
	bool active_ = false;
	bool host_inhibit_ = false;
	/// Latched by the first refused push; never cleared. See the class note.
	bool refused_ = false;
	uint32_t push_refused_ = 0;
};

} // namespace deluge::ui::shell
