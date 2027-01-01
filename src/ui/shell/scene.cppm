module;
#include "base/notify/dirty_set.h"

export module deluge.ui.shell.scene;
import std.compat;
import deluge.midi.device_id;
import deluge.ui.gfx.oled.geometry;
import deluge.base.containers.fixed_vector;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.grid.effects;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.oled.frame;
export import deluge.ui.shell.gesture;
export import deluge.ui.shell.profile;

export namespace deluge::ui::shell {

/// @brief Which scene a `SceneId` names -- the registry index, and the `SceneState` cache key.
///
/// `Null` through `Screensaver` are reserved for the shell's own scenes; application scenes number
/// from `FirstApp` upwards, leaving room for shell scenes to be added without renumbering anything
/// an application already registered. Every value must stay below `kMaxSceneKinds`.
enum class SceneKind : uint8_t {
	Null = 0,      ///< The scene `SceneStack::top()` reports when the stack is empty; swallows input.
	Popup,         ///< A transient message over whatever is beneath.
	Console,       ///< The scrolling log surface.
	Working,       ///< The "busy, please wait" indicator.
	Loading,       ///< Shown while a song is being read.
	Screensaver,   ///< The idle animation.
	Notification,  ///< The one-line top banner legacy's `displayNotification` draws.
	FirstApp = 16, ///< The first kind an application may register; application kinds run upwards.
};

/// @brief A readout of the song that its screen shows as it stands, where a scene draws one, and a popup shows
///        elsewhere.
enum class SongReadout : uint8_t {
	Tempo,       ///< the tempo, as it is set or asked for
	KeyAndScale, ///< the root note and scale
};

/// @brief Whether @p kind is a scene the notices show (`Notices`): a popup, the banner, the console or the working
///        animation.
[[nodiscard]] constexpr bool is_notice_scene(SceneKind kind) {
	return kind == SceneKind::Popup || kind == SceneKind::Notification || kind == SceneKind::Console
	       || kind == SceneKind::Working;
}

/// @brief How many `SceneKind` values exist: the size of the registry and of the state-slot array.
inline constexpr uint8_t kMaxSceneKinds = 48;
/// @brief The deepest the scene stack can go.
///
/// The legacy UI's deepest path is five (root -> clip minder -> sound editor -> context menu ->
/// rename); eight leaves headroom without making the state-slot array any larger.
inline constexpr uint8_t kStackDepth = 8;
/// @brief Bytes of saved state per `SceneKind`.
inline constexpr size_t kSceneStateBytes = 256;

/// @brief What to navigate to: a `SceneKind` plus the one argument that distinguishes instances of
///        it.
///
/// POD, comparable, and small enough to pass by value. `arg` is interpreted by the scene the
/// `kind` names -- a clip index, an output index, a browser kind -- and is handed to the scene as
/// `on_enter`'s parameter. It is deliberately *not* part of the `SceneState` cache key: state is
/// saved per `SceneKind`, so re-entering the same kind with a different `arg` restores the kind's
/// last saved state and then lets `on_enter` re-target it.
struct SceneId {
	SceneKind kind = SceneKind::Null;
	uint16_t arg = 0;
	bool operator==(const SceneId&) const = default;
};

/// @brief One scene's saved state: an opaque, fixed-size, 8-aligned byte block.
///
/// The shell never looks inside. A scene writes whatever POD it wants to survive a `replace_root`
/// in `save_state` and reads it back in `restore_state`; the alignment lets a scene `memcpy` a
/// struct containing 64-bit members in and out without a misaligned access.
///
/// @warning There is one slot per `SceneKind`, not one per `SceneId`, and the block is not
///          versioned -- a scene that changes its state layout must not expect to read an older
///          layout back. Slots live only as long as the `SceneStack`, so nothing persists across a
///          reboot.
struct SceneState {
	alignas(8) uint8_t bytes[kSceneStateBytes];
};
static_assert(sizeof(SceneState) == kSceneStateBytes);
static_assert(alignof(SceneState) == 8);

/// @brief One lowered input event, as a scene sees it.
///
/// A tagged struct rather than a variant: it is copied into every `handle()` call on the way down
/// the stack, so it stays POD, trivially copyable and small. `kind` says which fields carry
/// meaning; the rest keep their zero values and must not be read.
///
/// | `kind` | valid fields |
/// |---|---|
/// | `Pad` | `x`, `y` (absolute pad coordinates, sidebar included), `velocity` (0 on release), `on` |
/// | `Button` | `button`, `on` |
/// | `Encoder` | `encoder`, `delta` (signed detents, or an accelerated magnitude per `EncoderKind`) |
/// | `EncoderButton` | `button` (the encoder's own `*Enc` id), `on` |
/// | `AllReleased` | none -- the edge where the last held button and pad went up |
/// | `MidiNoteOn` | `device`, `channel` (channel or MPE zone), `data1` (note), `data2` (velocity) |
/// | `MidiCc` | `device`, `channel` (channel or MPE zone), `data1` (CC number), `data2` (CC value) |
/// | `MidiProgramChange` | `device`, `channel`, `data1` (program) |
/// | `MidiPitchBend` | `device`, `channel`, `data1` (low seven bits), `data2` (high seven bits) |
///
/// @note `AllReleased` is an edge, not a level: it fires once when the held set empties, and
///       `UiContext::held`/`held_pads` are the level a scene should test instead.
///
/// @par The MIDI kinds: learn offers
///
/// A MIDI message reaches the shell only as an offer for MIDI learn: `PlaybackHandler` asks the current UI first
/// (`UI::noteOnReceivedForMidiLearn` and its three siblings), and while the guest is the current UI it routes the
/// message here and acts on it only if nothing used it. The input-top scene is asked first -- the menu learns into its
/// focused item -- and then `services::MidiLearn`, the song view's learn. `Router::run_chain` carries them in that
/// order, synchronously, through `Shell::route_midi`; `InputLowering` never produces them.
///
/// @note `device` is a session handle (`midi::DeviceId`), not the cable itself: the shell carries it and the
///       scenes name the device by it. Its null value means "no message".
struct UiEvent {
	/// @brief Which shape this event has; see the table above.
	enum class Kind : uint8_t {
		Pad,
		Button,
		Encoder,
		EncoderButton,
		AllReleased,
		MidiNoteOn,
		MidiCc,
		MidiProgramChange,
		MidiPitchBend,
	};

	Kind kind;
	uint8_t x = 0;        ///< `Pad`: column, absolute.
	uint8_t y = 0;        ///< `Pad`: row, absolute.
	uint8_t velocity = 0; ///< `Pad`: strike velocity; 0 means release.
	bool on = false;      ///< `Pad`/`Button`/`EncoderButton`: true on press, false on release.
	/// `Pad`: the host claimed this press as a shortcut although SHIFT is up (the Deluge's guest: an audition held
	/// over the instrument clip view, the other half of `SoundEditor::potentialShortcutPadAction`'s gate). Never set
	/// on a release, nor on a pad from the board.
	bool shortcut_without_shift = false;
	ButtonId button = ButtonId::None;     ///< `Button`/`EncoderButton`: which button.
	widgets::core::EncoderRole encoder{}; ///< `Encoder`: which encoder turned.
	int8_t delta = 0;                     ///< `Encoder`: signed turn magnitude.
	/// `Encoder`: when the board decoded the turn, on `getSystemTime()`'s clock in microseconds; 0 when the host gave
	/// no time.
	uint64_t time_us = 0;
	/// The MIDI kinds: the channel; for a note-on or CC, the MPE zone `channelOrZone` mapped it to. Never a
	/// `+ IS_A_CC`/`+ IS_A_PC` composite -- that encoding is `LearnedMIDI`'s and the learner applies it.
	uint8_t channel = 0;
	/// The MIDI kinds' first data byte; see the table above.
	uint8_t data1 = 0;
	/// The MIDI kinds' second data byte; see the table above.
	uint8_t data2 = 0;
	/// The MIDI kinds: the device the message arrived on; none means "no message".
	deluge::midi::DeviceId device{};
};

/// @brief The hold time a context reports until a lowering says otherwise, in milliseconds: the legacy default hold
/// time
///        (`LoweringConfig::hold_time_ms`).
inline constexpr uint16_t kDefaultHoldTimeMs = 100;

/// @brief The buttons' presses as the lowering records them: which are down, which something already consumed, and
///        when each began.
///
/// `InputLowering` owns one and writes it; a `UiContext` reads it, so a scene asks about presses without the
/// lowering that produced them.
struct ButtonPresses {
	ButtonSet held;    ///< Buttons down right now.
	ButtonSet used_up; ///< Presses already consumed, cleared when the button goes down.
	/// The clock of each button's most recent press, in milliseconds.
	std::array<uint32_t, std::to_underlying(ButtonId::Count)> pressed_at{};

	/// @brief Has \p b's current press already been consumed?
	/// @param b The button.
	/// @return True if something has claimed the press.
	[[nodiscard]] constexpr bool press_used_up(ButtonId b) const { return used_up.has(b); }
	/// @brief When did \p b's current press begin?
	/// @param b The button.
	/// @return The clock of the press, or 0 if \p b is not held.
	[[nodiscard]] constexpr uint32_t held_since(ButtonId b) const {
		const size_t i = std::to_underlying(b);
		return (i < pressed_at.size() && held.has(b)) ? pressed_at[i] : 0;
	}
};

/// @brief The presses a context built without a lowering reports: none held, none consumed.
inline constexpr ButtonPresses kNoPresses{};

/// @brief Everything a scene may ask about the world *around* one `UiEvent`.
///
/// An aggregate of borrowed references built on the stack once per delivered event. It owns
/// nothing and outlives nothing.
struct UiContext {
	const ButtonSet& held;                   ///< Buttons down right now, this event included.
	const widgets::core::PadMask& held_pads; ///< Pads down right now, absolute coordinates.
	bool shift;                              ///< Is shift held (latched or physical)?
	bool sticky;                             ///< Is the shift latch engaged rather than the physical hold?
	uint32_t now_ms;                         ///< The tick's wall clock.
	const BoardProfile& profile;             ///< The board this event came from.
	/// The presses of the lowering that produced the event; `kNoPresses` in a context built without one (a spec, or
	/// a synthesised event).
	// NOLINTNEXTLINE(cppcoreguidelines-avoid-const-or-ref-data-members): borrowed, as `held` and `profile` are.
	const ButtonPresses& presses = kNoPresses;
	/// A press at least this long is a hold, in milliseconds: the lowering's `hold_time_ms()`.
	uint32_t hold_time_ms = kDefaultHoldTimeMs;
	/// The clock an encoder's acceleration is timed on, in milliseconds: legacy times it on the scheduler's clock
	/// (`EncoderAcceleration::advance(…, getSystemTime(), …)`) while its UI timers, and `now_ms`, run on audio
	/// samples. 0 in a context built without one.
	uint32_t acceleration_clock_ms = 0;
	/// Whether the shell reads the board itself, so routing runs what a host feeding it from legacy UIs ran around it:
	/// the scenes' hand-on (`Scene::hand_on`) and the root view's own claims (`Scene::handle_routed`).
	bool reads_board = false;

	/// @brief Has \p b's current press already been consumed by something else?
	///
	/// What `selectButtonPressUsedUp` and `recordButtonPressUsedUp` (`origin/main:src/deluge/hid/buttons.h`) are for
	/// one button each, for any button: a scene that acted on a *hold* marks the press used up so the release does not
	/// also act.
	/// @param b The button to ask about.
	/// @return True if the press was consumed.
	[[nodiscard]] constexpr bool press_used_up(ButtonId b) const { return presses.press_used_up(b); }
	/// @brief When did \p b's current press begin?
	/// @param b The button to ask about.
	/// @return The `now_ms` of the press, or 0 if `b` is not held.
	[[nodiscard]] constexpr uint32_t held_since(ButtonId b) const { return presses.held_since(b); }
};

/// @brief One thing the shell should do as a consequence of a scene's `handle()` or
///        `after_render()`.
///
/// A scene never touches the stack itself: it describes what should happen and the shell's router
/// applies it, so navigation is testable without a shell and one scene cannot re-enter another
/// mid-event. `kind` says which fields carry meaning.
///
// clang-format off
/// | `kind` | valid fields | effect |
/// |---|---|---|
/// | `Push` | `id` | `SceneStack::push(id)` |
/// | `Replace` | `id` | `SceneStack::replace_top(id)` -- the sideways move, **not** the root |
/// | `ReplaceRoot` | `id` | `SceneStack::replace_root(id)` |
/// | `Pop` | `pop_to` | `SceneStack::pop(pop_to)`; `SceneKind::Null` means "just the top" |
/// | `Remove` | `pop_to` | `SceneStack::remove(pop_to)` -- excise that one scene, wherever it sits, and leave everything else (above and below it) exactly where it was |
/// | `Popup` | `popup_string`, `popup_type`, `surface` | show a message, resolved through `BoardProfile::text` |
/// | `Repaint` | `surface` | invalidate that surface for the next tick; `SurfaceRole::None` is a no-op ("no surface, never matches", `surfaces.cppm`) |
/// | `RepaintAll` | none | invalidate every surface for the next tick, **the grid included** (`Router::grid_repaint_requested()` -- the only way to reach the grid, since `SurfaceRole` names OLED panels only) |
/// | `LockInput` | `lock` | take or release the input lock (the stem-export / song-load gate -- read the warning below before using it) |
/// | `UseUpSelect` | none | mark Select's current press used up, so its release does not act (`InputLowering::mark_press_used_up`) |
// clang-format on
///
/// @warning **`LockInput` is not scene-scoped, and a scene cannot release it from `on_exit`.**
///          It sets one bare global bool (`InputLowering::set_input_lock`, `input_lowering.cppm`) with
///          no owner and no refcount, and while it is set every event except
///          `DELUGE_EVENT_NO_PRESSES` is **dropped** -- encoder edges included
///          (`InputLowering::on_encoder_edges`). `on_exit()` returns `void`, so a scene that took the lock
///          and is then removed by anything other than its own `Result` -- an external `Pop`, a
///          `replace_root`, a song load -- physically cannot give it back, and the whole device
///          goes deaf until something else happens to clear it.
///
///          So a scene may only take it across a window it *itself* closes, and even then it is
///          rarely the right tool: it is the stem-export / song-load bracket
///          (`Shell::song_loading` is its only other raiser, and `Shell::describe` records it as
///          "one lock, one reason"), not legacy's `waitingForSDRoutineToEnd`. That gate **defers
///          and retries** where this one drops, and its port is `InputLowering::set_sd_busy`,
///          which deliberately has no `Action` behind it. A scene that merely wants to ignore
///          input for a while should just ignore it: `SceneStack::input_top()` routes every event
///          to the topmost non-input-transparent scene's own `handle()`, which is free to swallow
///          them (`ui/scenes/browser/browser_scene.cpp`'s `after_render` note records that choice and
///          why). A browser that took this lock while a directory listing was in flight would
///          leak it on exactly the external-removal path above.
///
/// @note `Replace` is deliberately the short name for the common case (swap the top) and
///       `ReplaceRoot` the long one for the rarer whole-stack move, matching the pair of
///       `SceneStack` methods rather than the pair of legacy function names.
///
/// @note **`Pop` with `pop_to == SceneKind::Null` is a blind "remove whatever is currently on
///       top"** -- it does not know or care which scene asked for it. That is exactly right for a
///       scene that really does expect to be the top (the ordinary case), but it is a structural
///       hazard for any scene that wants to close *itself specifically*: a `Notices`-driven overlay
///       (`Popup`/`Working`/`Console`) can legitimately be pushed above it between the render that
///       produced this `Result` and the router applying it, and a blind `Pop` would then remove the
///       overlay instead. `Remove` (with `pop_to` naming the caller's own kind) is what "close me,
///       leave whatever else is stacked alone" actually means -- see `MenuScene::handle`'s
///       root-`Back` case for the ported example: `Pop{.pop_to = FirstApp}` would be wrong
///       for the same reason `Pop{.pop_to = Null}` is -- `pop(kind)` still takes everything ABOVE
///       that kind down with it, tearing down a live `Working`/`Popup` along with the menu it was
///       shown over.
struct Action {
	/// @brief Which action this is; see the table above.
	enum class Kind : uint8_t {
		Push,
		Replace,
		ReplaceRoot,
		Pop,
		Remove,
		Popup,
		Repaint,
		RepaintAll,
		LockInput,
		/// Mark Select's current press used up, so its release does not act: legacy's
		/// `Buttons::selectButtonPressUsedUp = true` (`origin/main:src/deluge/hid/buttons.h`).
		UseUpSelect,
	};

	Kind kind;
	SceneId id{}; ///< `Push`/`Replace`/`ReplaceRoot`: the target.
	SceneKind pop_to =
	    SceneKind::Null; ///< `Pop`: pop down to and including this kind. `Remove`: the one kind to excise.
	/// `Popup`/`Repaint`: which surface. For `Repaint`, `SurfaceRole::None` is a no-op --
	/// it keeps the "no surface, never matches" meaning `surfaces.cppm` gives that enumerator
	/// everywhere else in the shell, rather than being overloaded here as an "all surfaces"
	/// sentinel; use `RepaintAll` for that.
	SurfaceRole surface = SurfaceRole::Main;
	bool lock = false;         ///< `LockInput`: true to take the lock, false to release.
	uint16_t popup_string = 0; ///< `Popup`: the string id to show.
	/// `Popup`: which flavour of popup, as `notify::Notice::popup_type` spells it -- the legacy
	/// `PopupType` value as a bare `uint8_t`, so this module does not have to reach into
	/// `hid/display`. 0 means "unspecified" and is mapped to the general-purpose popup, never to
	/// "no popup"; the popup service is what interprets the rest (how long it lingers, and what
	/// `hasPopupOfType`-style gating it participates in).
	uint8_t popup_type = 0;
	/// `Popup`: shows only if no popup is up -- main's `!display->hasPopup()` gate.
	bool popup_if_free = false;
};

/// @brief What one `handle()` or `after_render()` call decided.
///
/// `handled` stops the event travelling further down the stack; `actions` is what the shell should
/// do about it, applied in order. The two are independent: a scene may handle an event and ask for
/// nothing, or ask for a repaint while letting the event fall through.
///
/// Eight actions is well past what any single event produces (the busiest path is a pop
/// plus a push plus a popup); a ninth is dropped by `base::containers::FixedVector::push_back` rather than growing.
struct Result {
	bool handled = false;
	base::containers::FixedVector<Action, 8> actions;

	/// @brief The "I did nothing with this" result: not handled, no actions.
	constexpr static Result unhandled() { return {}; }
};

/// @brief What a scene claiming `GridPadClaim::ShortcutsOnly` makes of a pad press as it arrives
///        (`Scene::shortcut_press`).
enum class ShortcutPress : uint8_t {
	Pass,             ///< no shortcut: the press goes where the stack hands it (`Scene::hand_on`)
	Feed,             ///< a shortcut with SHIFT held: fed to the scene, to act on at the tick
	FeedWithoutShift, ///< a shortcut by an audition held instead of SHIFT: fed, marked so on the event
	Swallow,          ///< taken, and nothing done: a shortcut outside the UI modes it runs in
	Taken,            ///< taken and acted on already, at the press
};

/// @brief How much of the grid a scene consumes while it is the input top -- `Scene::grid_pad_claim()`'s
///        return type.
///
/// Declared at namespace scope, not nested in `Scene`, so a scene in another namespace (every
/// `MenuScene` override included) can name it as `deluge::ui::shell::GridPadClaim` rather than
/// reaching through `Scene::`.
///
/// `All`, `ShortcutsOnly` and `None` are legacy's three behaviours: `SoundEditor::padAction`
/// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) tries its shortcut arm only when the menu is not a settings or
/// note-editor menu, and forwards everything it did not claim to the root view by identity.
enum class GridPadClaim : uint8_t {
	/// The scene owns the grid; nothing is forwarded. Every root scene, every browser.
	All,
	/// The scene owns only the shortcut gesture, which it decides press by press (`Scene::shortcut_press`).
	/// Everything else forwards. The port of the shortcut arm running.
	ShortcutsOnly,
	/// The scene owns no grid pad. The port of the shortcut arm not running.
	None,
	/// The scene owns every pad but the audition column (`kDisplayWidth + 1`), which goes to the root view when the
	/// host's root is one that auditions: the sample browser's `padAction`.
	AllButAudition,
	/// The scene owns every pad but the audition column, which goes to the instrument clip view whenever the clip is
	/// an instrument clip, whatever the root view, and is swallowed otherwise: the sample marker editor's `padAction`.
	AllButClipAudition,
	/// The scene owns the audition column alone; every other pad goes to the root view as it is: the MIDI-learn and
	/// song-macro context menus' `padAction`, which hand the grid and the first sidebar column to the song view.
	AuditionOnly,
};

/// @brief The parts of the pad grid a scene draws itself -- `Scene::pad_regions()`'s return type.
///
/// Legacy asks every UI two separate questions, `renderMainPads` and `renderSidebar`
/// (`origin/main:src/deluge/gui/ui/ui.h`), and an overlay routinely answers them differently: `QwertyUI::drawKeys`
/// draws the main pads only (`origin/main:src/deluge/gui/ui/qwerty_ui.cpp`), leaving the sidebar to the view
/// beneath. A host that shares the pads with another owner hands each region over on its own.
enum class PadRegions : uint8_t {
	None = 0,    ///< Every pad is left to what is beneath.
	Main = 1,    ///< The main grid, columns `0 .. kDisplayWidth - 1`.
	Sidebar = 2, ///< The sidebar columns to the right of the main grid.
	All = 3,     ///< Both.
};

/// @brief The union of two region sets.
/// @param a,b The sets.
/// @return Every region in either.
constexpr PadRegions operator|(PadRegions a, PadRegions b) {
	return static_cast<PadRegions>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
}

/// @brief The intersection of two region sets.
/// @param a,b The sets.
/// @return The regions in both.
constexpr PadRegions operator&(PadRegions a, PadRegions b) {
	return static_cast<PadRegions>(static_cast<uint8_t>(a) & static_cast<uint8_t>(b));
}

/// @brief Add \p b's regions to \p a.
/// @param a The set to grow.
/// @param b The regions to add.
/// @return \p a.
constexpr PadRegions& operator|=(PadRegions& a, PadRegions b) {
	a = a | b;
	return a;
}

/// @brief The regions of \p a that are not in \p b.
/// @param a The set to take from.
/// @param b The regions to take away.
/// @return \p a less every region of \p b.
constexpr PadRegions regions_without(PadRegions a, PadRegions b) {
	return static_cast<PadRegions>(static_cast<uint8_t>(a) & ~static_cast<uint8_t>(b));
}

/// @brief Does \p set hold every region of \p region?
/// @param set The set asked about.
/// @param region The region, or regions, looked for.
/// @return True when \p region is not `None` and each of its bits is in \p set.
constexpr bool holds(PadRegions set, PadRegions region) {
	return region != PadRegions::None && (set & region) == region;
}

/// @brief One screen's worth of behaviour: what it draws, what it does with input, and what it
///        remembers.
///
/// Scenes are long-lived singletons owned by the application and registered once in a
/// `SceneRegistry`; the `SceneStack` only ever holds pointers to them, so a scene is entered and
/// exited many times over its life and must keep its own state across that. Every hook except
/// `kind()` and `handle()` has a do-nothing default, so a minimal scene is two overrides.
///
/// @warning A scene must never mutate the stack. It returns `Action`s and the shell applies them
///          after the call returns, which is what keeps a scene from being destroyed or re-entered
///          in the middle of its own method.
class Scene {
public:
	virtual ~Scene() = default;

	/// @brief The kind this scene is registered under.
	/// @return The registry index and state-slot key; must match the slot the registry holds it in.
	virtual SceneKind kind() const = 0;

	/// @name Rendering
	/// Called once per surface per tick, for each surface the scene is not transparent for. A
	/// scene that paints only one surface kind leaves the other default.
	/// @{
	/// @brief Draw this scene's contents on one OLED surface.
	/// @param role  Which surface is being drawn (`Main` on a single-panel board).
	/// @param frame The root frame for that surface, already clipped to its visible region.
	constexpr virtual void render_oled([[maybe_unused]] SurfaceRole role,
	                                   [[maybe_unused]] ui::widgets::oled::OledFrame& frame) {}
	/// @brief Draw this scene's contents on the pad grid.
	/// @param frame The root grid frame, spanning the main pads and the sidebar in one coordinate
	///              space.
	constexpr virtual void render_grid([[maybe_unused]] ui::widgets::grid::GridFrame& frame) {}
	/// @brief Declare this scene's LED and knob-indicator states for the tick.
	/// @param frame The tick's LED declarations, to be composed and flushed by the shell.
	constexpr virtual void leds([[maybe_unused]] widgets::core::LedFrame& frame) {}
	/// @}

	/// @brief Navigation derived from what this tick's render observed.
	///
	/// A widget claims its inputs while it is being drawn and hands back a `Response`; a scene
	/// stashes that in its own state during `render_*` and turns it into navigation here, rather
	/// than re-deriving it from the raw event in `handle()`. Runs once per tick per scene that was
	/// rendered, after every surface for that tick; its `Result` is applied exactly as a
	/// `handle()` result is.
	/// @return What the shell should do about this tick's render.
	constexpr virtual Result after_render() { return {}; }

	/// @brief React to one lowered input event.
	///
	/// The only pure-virtual hook besides `kind()`: a scene that wants nothing from input returns
	/// `Result::unhandled()` explicitly, so "swallows everything" is never the accident of a
	/// missing override.
	///
	/// @note This does not see an input this scene said its widgets own (`owns`).
	/// @param event The event.
	/// @param ctx   The world around it.
	/// @return Whether the event was handled, and what should happen next.
	virtual Result handle(const UiEvent& event, const UiContext& ctx) = 0;

	/// @brief Will this scene's next render have a widget claim \p event?
	///
	/// Asked, for a widget-owned shape (a select, gold, scroll or select-push turn or edge, or
	/// Back), while this scene takes the input and before the tick's render. True leaves the event
	/// for the render's widgets and routes it nowhere; false routes it to `handle()` at once and
	/// hides it from every frame. The answer must match what the render then claims: the shell
	/// counts any disagreement in `ownership_audit()`.
	/// @param event The event, in this tick's snapshot.
	/// @return False by default: the scene reads every input in `handle()`.
	[[nodiscard]] constexpr virtual bool owns([[maybe_unused]] const UiEvent& event) const { return false; }

	/// @brief Does this scene pass the pads, shift and held Select to the scene beneath it?
	///
	/// A scene beneath the one that takes the input renders covered (`ui::FrameInput::covered`):
	/// its frames read no pads, shift or held Select. A cover that answers true lets the scene
	/// beneath read them as if it took the input, as legacy's sample-browser context menu hands its
	/// pad presses to the browser's keyboard.
	/// @return False by default.
	[[nodiscard]] constexpr virtual bool passes_pads_beneath() const { return false; }

	/// @brief Does this root scene take the pad at (@p x, @p y) at the press, outside the tick?
	///
	/// A pad that plays a note must sound when it is pressed, as legacy's `padAction` sounded it, not at the next tick
	/// a busy render may hold back. A root scene answers true for those pads, and the host hands their presses to it
	/// through `Shell::route_live_pad` while nothing waits ahead of them (`Shell::live_pad_open`).
	/// @return False by default.
	[[nodiscard]] constexpr virtual bool claims_live_pad([[maybe_unused]] uint8_t x, [[maybe_unused]] uint8_t y) const {
		return false;
	}
	/// @brief Whether this root takes the audition column a scene over it leaves (`GridPadClaim::AllButAudition`,
	///        `AllButClipAudition`): a view that auditions its rows.
	/// @return False by default.
	[[nodiscard]] constexpr virtual bool takes_audition_column() const { return false; }

	/// @brief Does this scene pass the horizontal and vertical encoders to the root view?
	///
	/// A cover that answers true leaves the scrolling to the view the whole stack is over, whatever else is stacked
	/// between, as legacy's MIDI-learn and song-macro context menus hand both encoders to the song view past the menu
	/// that opened them. The router gives such an encoder to the bottom scene; a host whose root view is not a scene
	/// hands it to that view.
	/// @return False by default.
	[[nodiscard]] constexpr virtual bool passes_scroll_to_root() const noexcept { return false; }

	/// @brief Give @p event to the scene that takes it in this one's place, while this scene is stacked anywhere above
	///        the root: an editor laid over the scene it edits, as the menu's note editors leave their buttons and
	///        scroll turns to the clip whose notes they edit.
	/// @param event The event, before any scene has had it.
	/// @param root  The stack's root scene, or null.
	/// @return The scene that takes @p event, made ready to (`Shell::route_handed` routes it there, to
	///         `handle_handed`), or null to keep it. A scene may name itself, for an event it acts on as the one it
	///         hands on in place of handling (the menu closing on a pad it gives nothing). By default the root, for the
	///         audition column a scene leaves it (`GridPadClaim::AllButAudition`), and null for anything else.
	[[nodiscard]] constexpr virtual Scene* hand_on(const UiEvent& event, Scene* root) {
		return event.kind == UiEvent::Kind::Pad && grid_pad_claim() == GridPadClaim::AllButAudition ? root : nullptr;
	}
	/// @brief An event a stacked scene handed this one (`hand_on`), as `handle` takes one routed to it.
	/// @return `handle`'s answer by default.
	constexpr virtual Result handle_handed(const UiEvent& event, const UiContext& ctx) { return handle(event, ctx); }
	/// @brief An event the router routes to this scene as the one taking input, around `handle`: a root view's own
	///        claims (`UiContext::reads_board`).
	/// @return `handle`'s answer by default.
	constexpr virtual Result handle_routed(const UiEvent& event, const UiContext& ctx) { return handle(event, ctx); }

	/// @brief Advance any time-based state.
	/// @param dt_ms Milliseconds since this scene was last ticked.
	constexpr virtual void tick([[maybe_unused]] uint32_t dt_ms) {}

	/// @brief The shell's tick, with the clock it ran at: @p now_ms, and @p dt_ms since this scene's last tick (0 for a
	///        scene pushed since). A scene that keeps its own clock from its inputs' times (`UiContext::now_ms`) and
	///        its ticks takes the absolute time here: an input routed at a tick's time, or between ticks, would
	///        otherwise have the following interval counted again or lost. By default, `tick(dt_ms)`.
	constexpr virtual void tick_at(uint32_t now_ms, uint32_t dt_ms) {
		(void)now_ms;
		tick(dt_ms);
	}

	/// @name Lifecycle
	/// @{
	/// @brief Called when this scene is pushed or otherwise becomes the top.
	/// @param id The id it was entered with; `id.arg` is the scene's instance argument.
	/// @return False to refuse the entry, which rolls the push back and resumes the previous top.
	constexpr virtual bool on_enter([[maybe_unused]] const SceneId& id) { return true; }
	/// @brief Called when this scene leaves the stack.
	constexpr virtual void on_exit() {}
	/// @brief Called when a replace puts this scene in its own place at @p id (`SceneStack::replace_top`): by default
	///        the exit and the entry a replace by another scene would run. A scene whose exit ends something its
	///        re-entry does not (the menu's note editors) tells the two apart here.
	/// @return False to refuse the entry, as `on_enter`.
	constexpr virtual bool on_reenter(const SceneId& id) {
		on_exit();
		return on_enter(id);
	}
	/// @brief Called when this scene becomes the **input** top again because something above it
	///        left.
	///
	/// The port of `closeUI`'s `newUI->focusRegained()` (`origin/main:src/deluge/gui/ui/ui.cpp`), and it means the
	/// same thing: input reaches this scene again after reaching something else. The stack fires it
	/// only when `SceneStack::input_top()` genuinely changed hands, so a passive
	/// `input_transparent()` layer -- a popup, a console line, the working animation -- appearing
	/// over this scene and going away again is **not** an edge, in either direction. Legacy agrees:
	/// its popup is an OLED overlay (`OLED::popupText`), never a `UI` on `uiNavigationHierarchy`,
	/// so it never reaches `closeUI` either.
	///
	/// @note There is deliberately no `on_pause` dual. Nothing needs one yet -- `on_enter` already
	///       runs on the scene taking the top -- and adding one would put a hook on all thirty-odd
	///       scenes to serve no caller. If one is ever added it must be fired on exactly the same
	///       condition as this, or the pair stops being a pair.
	constexpr virtual void on_resume() {}
	/// @}

	/// @brief React to model changes published since the last tick.
	/// @param dirty What changed.
	constexpr virtual void on_model_changed([[maybe_unused]] const base::notify::DirtySet& dirty) {}

	/// @name Composition
	/// How the shell composes this scene with the ones beneath it.
	/// @{
	/// @brief Should what is beneath be dimmed and this scene composited over it?
	[[nodiscard]] constexpr virtual bool is_grid_overlay() const { return false; }
	/// @brief Does this scene cover the grid completely, so scenes beneath need not render?
	[[nodiscard]] constexpr virtual bool occludes_grid() const { return false; }
	/// @brief Which parts of the pad grid this scene draws itself, rather than leaving to what is
	///        beneath?
	///
	/// A host that shares the pads with another owner (`app/guest.h`'s guest) hands each
	/// region to that owner while no scene on its stack draws it. An overlay that paints the main
	/// pads over what is beneath -- a keyboard, a waveform -- answers `Main` and leaves the sidebar
	/// to the view beneath, as legacy's overlays do by not overriding `renderSidebar`. One whose only
	/// grid pixels are a shortcut blink, or none at all, keeps the default.
	/// @return `None` for a grid overlay, `All` otherwise, by default.
	[[nodiscard]] constexpr virtual PadRegions pad_regions() const {
		return is_grid_overlay() ? PadRegions::None : PadRegions::All;
	}
	/// @brief Does this scene draw any pads of its own?
	/// @return `pad_regions() != PadRegions::None`.
	[[nodiscard]] constexpr bool draws_pads() const { return pad_regions() != PadRegions::None; }
	/// @brief Should the scene beneath still draw \p role, with this scene drawn over it?
	/// @param role The surface in question.
	[[nodiscard]] constexpr virtual bool oled_transparent([[maybe_unused]] SurfaceRole role) const { return false; }
	/// @brief Where a scene that is transparent on \p role paints, on a panel of \p panel's size, in the panel's
	///        coordinates: everything outside it is what lies beneath. A host whose view beneath is not a scene
	///        (`app/guest.h`'s guest over a legacy view) lets that view draw and copies only this rectangle
	///        over it.
	/// @return Nothing by default: the scene cannot say, so a host copies the whole panel.
	[[nodiscard]] constexpr virtual std::optional<gfx::oled::Rect> oled_footprint(SurfaceRole /*role*/,
	                                                                              gfx::oled::Size /*panel*/) const {
		return std::nullopt;
	}
	/// @brief Is this scene passive: drawn over whatever is beneath, but never taking its input?
	///
	/// A popup, a console line and the working animation are the shipped cases: legacy draws all
	/// three straight into the OLED image on their way out (`OLED::sendMainImage`,
	/// `origin/main:src/deluge/hid/display/oled.cpp`) and no key press, pad or encoder ever reaches them -- the
	/// UI underneath keeps running exactly as it was. Without this flag, a scene that merely
	/// *sits* on the stack would take the input focus away from the scene it is drawn over, which
	/// would make a console message deafen the view beneath it for as long as the line is up.
	///
	/// The shell reads it in two places, and they must agree:
	/// - **Routing.** `SceneStack::input_top()` -- the topmost scene that is *not*
	///   input-transparent -- is the scene `Router::route` calls `handle()` on,
	///   rather than `top()`.
	/// - **Focus.** That same scene is the one whose render frames are built with
	///   `InputMask::all()`; every other layer in the pass, above or below, gets
	///   `InputMask::none()` and therefore paints normally but reads 0/false and claims nothing.
	///
	/// @return True to pass input through to the scene beneath; false (the default) to take it.
	[[nodiscard]] constexpr virtual bool input_transparent() const { return false; }
	/// @brief Is this scene a popup in the panel's one popup slot (legacy's display has one: a popup, the notification
	///        banner and the knob value popup each replace whichever held it)? `Notices` keeps only the newest stacked.
	/// @return False (the default) for every other scene.
	[[nodiscard]] constexpr virtual bool in_popup_slot() const { return false; }
	/// @brief Does this scene's `f.select_pressed()` fire on Select's release rather than its press?
	///
	/// Legacy's sound editor acts on the release of a press nothing used up (`InputLowering::select_on_release`);
	/// every other UI acts on the press.
	/// @return True for the release; false (the default) for the press.
	[[nodiscard]] constexpr virtual bool select_acts_on_release() const { return false; }
	/// @brief Is the scene in a mode in which Select's release does nothing?
	///
	/// Legacy's sound editor acts on the release only in its ordinary modes (`SoundEditor::buttonAction`,
	/// `origin/main:src/deluge/gui/ui/sound_editor.cpp`); MIDI learn, which it enters itself, is not one of them. Read
	/// with `select_acts_on_release`.
	/// @return True while the release is refused; false (the default) otherwise.
	[[nodiscard]] constexpr virtual bool select_release_blocked() const { return false; }
	/// @brief Which grid pads this scene consumes.
	///
	/// The rest are forwarded to the legacy root view by `ports/shell_pad_forward.cpp`, as
	/// `SoundEditor::padAction` forwards them. **`All` is the default on purpose**: every scene
	/// that existed before this virtual keeps exactly today's behaviour, and a scene that forgets
	/// to answer forwards nothing rather than forwarding something it meant to keep.
	///
	/// @note Under `ShortcutsOnly` the scene decides each press itself, as it arrives (`shortcut_press`).
	[[nodiscard]] constexpr virtual GridPadClaim grid_pad_claim() const { return GridPadClaim::All; }
	/// @brief Under `GridPadClaim::ShortcutsOnly`, what this scene makes of the pad press @p press, asked as it
	///        arrives rather than at the tick: the UI facts it turns on (SHIFT, a held audition) can change before the
	///        tick drains it. @p root is the root scene beneath, or null.
	/// @return `Pass` (the default): the press is no shortcut.
	constexpr virtual ShortcutPress shortcut_press([[maybe_unused]] const UiEvent& press,
	                                               [[maybe_unused]] Scene* root) {
		return ShortcutPress::Pass;
	}
	/// @brief Which pad rows and columns this scene wants greyed out.
	/// @return The mask; all-zero (the default) greys nothing.
	[[nodiscard]] constexpr virtual widgets::grid::GreyoutMask greyout_mask() const { return {}; }
	/// @brief Whether a change of this scene's greyout applies at once rather than fading: legacy's
	///        `PadLEDs::reassessGreyout(true)` (`origin/main:src/deluge/hid/led/pad_leds.h`), which the sample browser
	/// asks for at every change of its pads.
	/// @return False (the default): the change fades, as `reassessGreyout()` does.
	[[nodiscard]] constexpr virtual bool greyout_changes_instantly() const { return false; }
	/// @brief Is this scene a **root view** -- one of the things legacy calls a `RootUI`?
	///
	/// Not a composition question like the rest of this group, but it lives here because it is a
	/// property of what the scene *is* rather than of what it does.
	///
	/// @par Who reads it, and what each one gates
	///
	/// Two services, and they gate different amounts:
	///
	///   * `services::GlobalControls` gates **one group** of arms -- its port of
	///     `View::buttonAction` (`GlobalControls::handle`'s `view_button_action` call). Its other
	///     group, the port of `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`)'s tail, is deliberately
	///     *ungated*, because legacy runs that tail for any current UI. The two reachability rules below are why one
	///     call is gated and the other is not.
	///   * `services::MidiLearn` gates **all four of its `View::buttonAction` arms** and only those
	///     (`MidiLearn::handle`, `services/midi_learn.h`). It is the consumer that made the gate
	///     load-bearing, because `MidiLearn` is routed last and therefore sees a `LEARN` press under
	///     a non-root scene where legacy hands it to `SoundEditor::buttonAction`'s own arm.
	///
	///     The MIDI kinds sit deliberately *above* the gate (`MidiLearn::handle`), gated only on the
	///     service's own learn mode: legacy reaches `View`'s learn from `PlaybackHandler` with no root-UI
	///     test anywhere on the path, so gating them would invent a restriction legacy does not have.
	///
	///   * `Shell::route_handed` asks only the scenes above a bottom scene that is a root, and hands that one to
	///     `hand_on` as the root; a bottom scene that is not one is asked like any other.
	///
	/// @warning **Keep this list current.** Whoever adds another reader of `is_root()` adds it here,
	///          with what it gates; a stale list reads as evidence that the gate has one consumer
	///          when it has several.
	///
	/// @par Why the shell needs this at all
	///
	/// Legacy has two dispatch fallbacks with **two different reachability rules**, and a service
	/// routed at the end of the chain has to honour both:
	///
	///   * `Buttons::buttonAction`'s tail (`origin/main:src/deluge/hid/buttons.cpp`) runs for **any** current UI
	///     that returned `NOT_DEALT_WITH` from `getCurrentUI()->buttonAction` (`origin/main:src/deluge/gui/ui/ui.h`),
	///     root or not. That group needs no gate.
	///   * `View::buttonAction` is reached only from a **root view**. `UI::buttonAction`'s base implementation is
	///     `return ActionResult::NOT_DEALT_WITH` (`origin/main:src/deluge/gui/ui/ui.h`) -- it does *not* forward to
	///     `view`, unlike main's three mod hooks (`origin/main:src/deluge/gui/ui/ui.cpp`), which do
	///     (`origin/main:src/deluge/gui/ui/ui.cpp`'s hooks call `root_knobs::turn`/`mod_button`/`push` instead). In
	///     `main`, `grep "public RootUI"` finds exactly two classes, `TimelineView`
	///     (`origin/main:src/deluge/gui/views/timeline_view.h`) and `KeyboardScreen`
	///     (`origin/main:src/deluge/gui/ui/keyboard/keyboard_screen.h`), and **both** forward to `View::buttonAction`
	///     (`TimelineView::buttonAction` in `origin/main:src/deluge/gui/views/timeline_view.cpp`,
	///     `KeyboardScreen::buttonAction`). So "is the current UI the root UI" is not an approximation of that
	///     reachability rule -- it **is** the rule, exactly.
	///
	/// `services::GlobalControls` ports both groups and gates only the second on
	/// `SceneStack::input_top().is_root()`. `services::MidiLearn` ports only arms of the second
	/// kind, which is why its gate covers everything it does.
	///
	/// @note A `Scene` virtual rather than a stack-position rule (`input_top() == scenes()[0]`)
	///       deliberately. A position rule cannot be driven from a spec that holds no real scene:
	///       registry scenes are process singletons, so a rig would have to push one and leak it
	///       into the next example. A predicate a spec-local scene can override keeps the gated
	///       arms live and testable with no shared state.
	///
	/// @return True for a root view; false (the default) for every overlay, menu, browser and
	///         editor.
	[[nodiscard]] constexpr virtual bool is_root() const { return false; }

	/// @return What this scene is in the middle of, from its own state (`gesture.cppm`): none by default.
	[[nodiscard]] constexpr virtual Gestures gestures() const { return {}; }
	/// @}

	/// @brief Whether this scene's own screen shows @p what as it stands, so that a request to show it needs no popup.
	/// @param what The readout.
	/// @return False (the default) for every scene whose screen does not.
	[[nodiscard]] constexpr virtual bool draws_song_readout([[maybe_unused]] SongReadout what) const { return false; }

	/// @name Saved state
	/// `replace_root` saves and restores; `SceneStack::remove` also saves (the excised scene, alone)
	/// but never restores -- there is no argument-carrying re-entry to restore into, the way
	/// `replace_root` has. `pop` and `replace_top` do neither.
	/// @{
	/// @brief Write whatever should survive being replaced as root into \p state.
	/// @param state The scene's slot, to be filled in.
	constexpr virtual void save_state([[maybe_unused]] SceneState& state) const {}
	/// @brief Read back what a previous `save_state` wrote.
	/// @param state A slot this scene previously saved to.
	constexpr virtual void restore_state([[maybe_unused]] const SceneState& state) {}
	/// @}

	/// @brief When this scene next needs a `tick()` even with no input.
	///
	/// **"Wake me later" means "repaint me later".** `Shell::tick`'s step 8b arms the surfaces
	/// `timer_repaints()` names at exactly this deadline, so a timer *is* an animation request and a
	/// scene that overrides this hook gets its blink, scroll or countdown without arming anything
	/// itself.
	///
	/// The two are folded together on purpose. A timer that only fed `Shell::compute_next_wake`
	/// left whether the woken tick drew anything to `RepaintGate::needs_frame`, so every animated
	/// scene would also have to call `f.gate().request_repaint_after(period_ms, f.now_ms())` from
	/// inside its own `render_*` -- and omitting that arm is silent: a blink never blinks, and for
	/// a poll like `RecorderScene`'s the completion check never runs, so a finished recording is
	/// never noticed. A defect shape that easy to miss is a missing default, not a series of
	/// mistakes.
	///
	/// A scene may still arm a gate from its own `render_*`, and several do: an arm computed from
	/// the phase actually being drawn (`MenuScene::render_grid`'s `ms_to_next_step`) is tighter
	/// than this hook's single per-scene answer, and a *widget* has no other way to ask. Those arms
	/// are refinements on top of step 8b, not a substitute for it.
	///
	/// **Zero is a legal answer, and it means "next tick", not "never".** It reaches
	/// `RepaintGate::request_repaint_after(0, now_ms)`, which sets the deadline to `now_ms` --
	/// due on the following tick, since `needs_frame` tests `now_ms - deadline >= 0` -- and it is
	/// the same idiom `Shell::tick`'s own step 8a already uses to turn a router `Repaint` into a
	/// wake (`Shell::tick`). It is not a busy loop: the shell still only ticks when its host
	/// asks it to, and the grid's flush diffs against `last_sent`, so a repaint that changed no
	/// pixel costs no blit. It IS a per-tick blit on an OLED surface, which has no such diff, so a
	/// scene that returns zero should claim `{.oled = false}` in `timer_repaints()` unless its OLED
	/// content really does change every tick.
	///
	/// A *frame* animation, one that redraws every frame rather than at a deadline, is not this
	/// hook's: it is `frame_driven()`, woken at the board's frame period.
	///
	/// @return Milliseconds from now, or `std::nullopt` for "no timer".
	/// @see timer_repaints, for which surfaces (if any) that deadline arms.
	[[nodiscard]] constexpr virtual std::optional<uint32_t> next_timer() const { return std::nullopt; }

	/// @brief Is this scene waiting on the card, so that input must wait too, as legacy's SD-routine gate made it?
	///
	/// While any stacked scene answers true the shell holds the SD-routine lock (`InputLowering::set_sd_busy`):
	/// presses, pads and encoder turns are queued as they arrive and replayed in order, each at the clock it arrived
	/// at, once no scene waits. The lock is taken at the end of the tick in which a scene starts waiting and released
	/// at the start of the tick after it stops, before input is routed. A browser answers true while its folder
	/// lists.
	/// @return Whether input waits.
	[[nodiscard]] constexpr virtual bool defers_input() const { return false; }

	/// @brief Does this scene animate every frame, as legacy's `graphicsRoutine` does?
	///
	/// A frame-driven scene is woken, and its `timer_repaints()` surfaces repainted, once every
	/// `ShellConfig::frame_ms`, the board's frame period (the Deluge's is its 15 ms graphics routine,
	/// `UITimerManager::routine`'s `TimerName::GRAPHICS_ROUTINE` (`origin/main:src/deluge/gui/ui_timer_manager.h`)
	/// arm), or at its own `next_timer()` when that is sooner. Ticks between frames do not repaint it. A scene that
	/// stops being frame-driven still gets the frame its last frame-driven tick armed, which draws it stopped. The
	/// audio clip's play cursor is the case: a column that may move on any frame, which no deadline
	/// can name.
	/// @return True while the scene animates every frame; false (the default) otherwise.
	[[nodiscard]] constexpr virtual bool frame_driven() const { return false; }

	/// @brief Which of this scene's own surfaces `next_timer()`'s deadline should repaint.
	///
	/// **A `Scene` that does not override this arms both**, which is what makes `next_timer()` mean
	/// "repaint me later" (see it). That default lives in *this function's body*
	/// (`return {true, true};`) and deliberately **not** in `RepaintSurfaces`' member initialisers,
	/// which are `false`. The distinction is the whole safety property of the type: with `true`
	/// members, the natural override
	///
	/// ```cpp
	/// RepaintSurfaces timer_repaints() const override { return {.grid = true}; }
	/// ```
	///
	/// would silently also claim the OLED, because a designated initializer leaves unnamed members at
	/// their member default -- arming an unconditional per-timer blit on every OLED panel at the
	/// timer's rate. With
	/// `false` members, a designated initializer can only ever arm what the author named, and the
	/// "both" default is still reached by anyone who overrides nothing.
	///
	/// **Per-surface, not all-or-nothing.** Arming every surface a scene is drawn on from one shared
	/// deadline only costs a repaint of an unchanged frame on the grid, whose `Shell::flush` diffs
	/// against `last_sent` and blits nothing when a repaint changed no pixel -- but the OLED panels
	/// have no such diff: `flush` blits an OLED surface unconditionally once it has rendered.
	/// `MenuScene::next_timer()` returns a constant interval whenever the focused node has shortcut
	/// or source pads (`menu_scene.cpp`), which is purely a GRID concern -- the submenu's OLED content
	/// never depends on that blink -- so arming the OLED gates from it too would have both panels
	/// blitting unconditionally, forever, at the timer's own cadence. No golden or pixel comparison
	/// can see this: the content blitted is byte-identical every time, which is exactly why it is a
	/// battery cost rather than a correctness bug, and exactly why it needs a name rather than a
	/// note.
	///
	/// Override this (`MenuScene` does, `{.oled = false, .grid = true}`) when a scene's timer has a
	/// visible consequence on only one kind of surface. A scene that needs both -- `RecorderScene`'s
	/// poll updates the OLED word AND, through the grid, keeps running under its own popup
	/// (`recorder_scene.h`'s class note) -- takes the default and pays for both, correctly.
	///
	/// **A claim, not a prediction -- and only honoured where the scene can paint.** The render functions draw
	/// from a base up: `Shell::render_grid` from `Shell::grid_base()`, `Shell::render_oled` from
	/// `Shell::oled_lowest(role)`, per role. Step 8b arms a claimed surface only for a scene at or above that surface's
	/// base, because a covered scene arming a gate buys a repaint it can never appear in -- and on the OLED that is a
	/// blit. A covered scene loses nothing else: `compute_next_wake` still wakes the shell at its deadline, and
	/// `Shell::tick_stack` still calls `tick(dt)` on it.
	///
	/// @return `{true, true}` (what the un-overridden body below returns) to arm both kinds of
	///         surface at the timer's deadline; `{false, false}` -- which is what a
	///         default-constructed `RepaintSurfaces` is -- for a timer with no visible consequence
	///         at all: state a later input will read, a deadline that only matters once something
	///         else happens. That makes `Shell::tick` wake the shell for it without dirtying either.
	struct RepaintSurfaces {
		/// @brief Arm the OLED panels. **Defaults to `false` on purpose** -- see this struct's
		///        owning function: an unnamed member of a designated initializer must not arm a
		///        surface the author did not ask for. The "both" default is the base body's, not
		///        the type's.
		bool oled = false;
		/// @brief Arm the grid. `false` for the same reason `oled` is.
		bool grid = false;
		/// @brief Whether this asks for anything at all -- the full opt-out. **Not** the test
		///        `compute_next_wake` skips on: that one is `Shell::timer_arms_a_gate`, which also
		///        answers false for a covered scene and for an OLED-only claim on a profile with no
		///        OLED surfaces.
		constexpr bool any() const { return oled || grid; }
	};
	[[nodiscard]] constexpr virtual RepaintSurfaces timer_repaints() const { return {.oled = true, .grid = true}; }
};

// The property the member defaults exist for, checked by the compiler rather than by review:
// naming one surface must never arm the other, and the "both" default belongs to
// `Scene::timer_repaints()`'s body rather than to the type. It costs nothing and it fails at the
// build if anyone puts the `true`s back on the members. (Namespace scope and not class scope: a
// nested class's default member initializers are not usable inside the enclosing class's body.)
static_assert(!Scene::RepaintSurfaces{.grid = true}.oled, "naming .grid must not arm the OLED");
static_assert(!Scene::RepaintSurfaces{.oled = true}.grid, "naming .oled must not arm the grid");
static_assert(!Scene::RepaintSurfaces{}.any(), "a default-constructed claim arms nothing");

/// @brief The application's scene table: one pointer per `SceneKind`, indexed by the kind itself.
///
/// A borrowed view over an array the application owns (a `static constexpr`-sized array of
/// pointers to its scene singletons), so the registry itself allocates nothing and a spec can hand
/// the stack a table of two test scenes. Kinds the application does not implement are left null.
struct SceneRegistry {
	std::span<Scene* const> by_kind;

	/// @brief The scene registered for \p k.
	/// @param k The kind to look up.
	/// @return The scene, or null when \p k is unregistered or past the end of `by_kind` -- a
	///         short table is a table whose later kinds are simply not implemented, never an
	///         out-of-bounds read.
	[[nodiscard]] constexpr Scene* find(SceneKind k) const {
		const size_t i = static_cast<size_t>(k);
		return i < by_kind.size() ? by_kind[i] : nullptr;
	}
};

} // namespace deluge::ui::shell
