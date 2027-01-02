export module deluge.ui.shell.router;
import std.compat;
export import deluge.ui.shell.input_lowering;
export import deluge.ui.shell.profile;
export import deluge.ui.shell.scene;
export import deluge.ui.shell.scene_stack;
export import deluge.ui.shell.service;

export namespace deluge::ui::shell {

/// @brief The services the `Router` consults alongside the scene stack.
///
/// Each slot defaults to `null_service()`, so a `Router` built with `Services{}` -- or with only
/// the slots a caller cares about set -- runs the full legacy chain shape with the unfilled
/// slots contributing nothing. The application fills all three, and `Router::route` has a step
/// for each.
struct Services {
	Service* mod_knobs = &null_service();
	Service* global_controls = &null_service();
	Service* midi_learn = &null_service();
	Service* load_save = &null_service(); ///< presents loads, saves, imports and failures; not routed
	Service* edits = &null_service();     ///< presents instrument, output and session-edit outcomes; not routed
};

/// @brief The shell's routing chain: the top scene, then the mod-knob bar, then the global
///        controls, then MIDI learn.
///
/// The tail half is `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`)'s shape exactly --
/// `getCurrentUI()->buttonAction` (`origin/main:src/deluge/gui/ui/ui.h`) at `origin/main:src/deluge/hid/buttons.cpp`,
/// then its tail. The `mod_knobs` step sits between them because `mod_knobs` is the port of `View`, and `View` is what
/// `UI`'s **base-class** hooks forward to; see `route()`.
///
/// The scene step is `SceneStack::input_top()` -- the topmost scene that is not
/// `Scene::input_transparent()` -- rather than `top()`, so a passive overlay (popup, console,
/// working animation) drawn over a scene does not intercept that scene's input.
///
/// A `Router` owns no scenes and no services -- it borrows the `SceneStack` and `InputLowering`
/// the shell already has, and the `Services` it is built with -- and applies every `Result` it
/// gets back through `apply()`, in order, whether or not that step went on to handle the event.
/// Routing stops at the first step that reports `handled`; an event nothing handles is counted by
/// `dropped_events()`.
///
/// @note Never mutates the stack directly. `apply()` is the only place `Push`/`Replace`/
///       `ReplaceRoot`/`Pop` reach `SceneStack`, which is what keeps a `Scene::handle()` call from
///       ever reentering the stack it is itself being called through.
class Router {
public:
	/// @brief Build a router over \p stack and \p lowering, consulting \p services.
	/// @param stack    The scene stack to route to and apply navigation actions on.
	/// @param services The mod-knob/global-controls/MIDI-learn services; unfilled slots default to
	///                 `null_service()`.
	/// @param lowering The lowering `LockInput` actions take effect on.
	constexpr Router(SceneStack& stack, Services services, InputLowering& lowering)
	    : stack_(stack), services_(services), lowering_(lowering) {}

	/// @brief Replace the services this router consults, after construction.
	///
	/// A `Router` holds `Services` **by value** (`services_` below), so re-seating a `Shell`'s
	/// services is not one assignment but three: the shell's own copy, this one, and the
	/// deduplicated `Shell::service_list_` the per-tick hooks run over. `Shell::set_services` is
	/// the only caller and does all three; see its doc for why a service cannot be installed at
	/// construction in the first place.
	/// @param services The new slots; unfilled ones default to `null_service()`, as at
	///                 construction.
	constexpr void set_services(Services services) { services_ = services; }

	/// @brief Hand @p event to the global controls alone, applying its result: an input no scene takes, as the tempo
	///        encoder's turn under a UI over the root.
	/// @return Whether the global controls took it.
	bool route_to_global_controls(const UiEvent& event, const UiContext& ctx);

	/// @brief Ask the global controls' pre-arm (`Service::pre_arm`) about @p event, before it is routed anywhere.
	/// @return What the shell does first.
	[[nodiscard]] Service::PreArm pre_arm(const UiEvent& event, const UiContext& ctx) const;

	/// @brief Offer a button the root scene declined, after a UI over it handed the button down, to
	///        `View::buttonAction`'s arms (`GlobalControls::handed_down_button`).
	/// main's root views answer a handed-down button through their own `buttonAction`, which ends in
	/// `View::buttonAction` (`origin/main:src/deluge/gui/views/view.cpp`); the recorder's SYNC_SCALING release with
	/// fill mode on is one (its fill arm turns fill mode off).
	/// @return Whether an arm took it.
	bool offer_view_arms(const UiEvent& event, const UiContext& ctx);

	/// @brief Route one event through the full chain: top scene -> `mod_knobs` ->
	///        `global_controls` -> `midi_learn` -> drop.
	///
	/// `services.mod_knobs->handle` is only consulted when \p event is a mod button, a gold-knob
	/// turn or a gold-knob push (`ButtonId::Mod0..Mod7`, `EncoderRole::GoldUpper/GoldLower`,
	/// `ButtonId::ModEnc0/ModEnc1`), and then only once the top scene has declined it; anything
	/// else goes from the scene straight to `global_controls`.
	///
	/// @par Why the scene comes first
	///
	/// `mod_knobs` is the port of `View`, and legacy never dispatches to `view` directly for
	/// either of these two event shapes. `interpretEncoders` calls
	/// `getCurrentUI()->modEncoderAction(e, offset_accelerated)` (`origin/main:src/deluge/gui/ui/ui.h`)
	/// (`origin/main:src/deluge/hid/encoder_input.cpp`) and
	/// `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`)'s
	/// mod-button loop calls `getCurrentUI()->modButtonAction(i, on)` (`origin/main:src/deluge/hid/buttons.cpp`).
	/// main's `UI::modEncoderAction` and `UI::modButtonAction` (`origin/main:src/deluge/gui/ui/ui.cpp`) are the
	/// **base-class** implementations, and both do nothing but forward to `view`
	/// (`origin/main:src/deluge/gui/ui/ui.cpp`'s hooks call `root_knobs::turn` and `root_knobs::mod_button` instead) --
	/// so the current UI gets first refusal and `View` is the fallback. Six UIs override the first
	/// (`SoundEditor`; `ArrangerView`, `origin/main:src/deluge/gui/views/arranger_view.h`;
	/// main's automation view, `origin/main:src/deluge/gui/views/automation_view.h`; `PerformanceView`,
	/// `origin/main:src/deluge/gui/views/performance_view.h`; `SessionView`,
	/// `origin/main:src/deluge/gui/views/session_view.h`; `InstrumentClipView`,
	/// `origin/main:src/deluge/gui/views/instrument_clip_view.h`) and two override the second
	/// (`SessionView`, `origin/main:src/deluge/gui/views/session_view.h`; `PerformanceView`,
	/// `origin/main:src/deluge/gui/views/performance_view.h`).
	///
	/// Putting `mod_knobs` first would have a concrete cost: `SoundEditor::modEncoderAction`'s
	/// MIDI-learn arm (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), whose port is `MenuScene`, could never
	/// fire -- the service would claim the turn first.
	///
	/// A gold knob's own push (`ButtonId::ModEnc0`/`ButtonId::ModEnc1`) is a `mod_knobs` event too, reached from the
	/// same dispatcher one step lower: `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`) handles
	/// `MOD_ENCODER_0`/`MOD_ENCODER_1` in the tail (`origin/main:src/deluge/hid/buttons.cpp`), after the scene's own
	/// `buttonAction` call, and what it runs there is
	/// `getCurrentUI()->modEncoderButtonAction(n, on)` (`origin/main:src/deluge/gui/ui/ui.h`) -- main's
	/// `UI::modEncoderButtonAction` (`origin/main:src/deluge/gui/ui/ui.cpp`) being another bare forward to `view`
	/// (`origin/main:src/deluge/gui/ui/ui.cpp`'s calls `root_knobs::push` instead), overridden by five UIs
	/// (`origin/main:src/deluge/gui/views/instrument_clip_view.h`, `SoundEditor::modEncoderButtonAction` in
	/// `origin/main:src/deluge/gui/ui/sound_editor.h`, `origin/main:src/deluge/gui/views/session_view.h`,
	/// `origin/main:src/deluge/gui/views/performance_view.h`, `origin/main:src/deluge/gui/views/automation_view.h`).
	/// Every `Result` along the way is `apply()`d at once, `handled` or not, and routing stops at the first `handled`
	/// one.
	/// @param event The event to route.
	/// @param ctx   The world around it.
	/// @return True if some step of the chain reported `handled`; false if the event fell off the
	///         end and was counted by `dropped_events()`. Almost every caller ignores it -- the
	///         one that does not is `Shell::route_midi`, whose own caller is a legacy `UI` hook
	///         that must answer legacy's
	///         `if (getCurrentUI()->...) {} else { view. ... }` (`origin/main:src/deluge/gui/ui/ui.h`) with a bool.
	bool route(const UiEvent& event, const UiContext& ctx);

	/// @brief Apply every action in \p result, in order.
	///
	/// `Push`/`Replace`/`ReplaceRoot`/`Pop` reach `SceneStack`; `Popup` stores its string and type
	/// for `pending_popup_string()`/`pending_popup_type()`; `Repaint` sets the named surface's
	/// flag (a `surface` of `SurfaceRole::None` is a no-op -- see `repaint_requested()`);
	/// `RepaintAll` sets every surface's flag **and the grid's** (`grid_repaint_requested()`);
	/// `LockInput` calls `InputLowering::set_input_lock`.
	/// @param result The result to apply.
	void apply(const Result& result);

	/// @brief Has a `Repaint`/`RepaintAll` action requested \p role since the last
	///        `clear_repaint_requests()`?
	/// @param role The surface to ask about.
	/// @return True if requested; false for `SurfaceRole::None`, which keeps its "no surface,
	///         never matches" meaning here (`surfaces.cppm`) and is never itself a requestable slot.
	bool repaint_requested(SurfaceRole role) const;
	/// @brief Has a `RepaintAll` action requested the **grid** since the last
	///        `clear_repaint_requests()`?
	///
	/// Separate from `repaint_requested()` because `SurfaceRole` names OLED panels only
	/// (`SurfaceRole` in `ui/shell/profile.cppm`) -- there is no role a `Repaint` action could give the grid, so
	/// `RepaintAll` is the one action that reaches it and this is the one way to ask.
	///
	/// A scene that changes what the *pads* show from `handle()` -- `MarkerScene::handle`'s select
	/// turn, `BrowserScene::handle`'s -- says so through `RepaintAll`; the grid's own gate is armed
	/// only by `render_grid`.
	/// @return True if a `RepaintAll` has been applied since the last clear.
	[[nodiscard]] constexpr bool grid_repaint_requested() const { return grid_repaint_; }
	/// @brief Clear every surface's repaint flag, the grid's included.
	///
	/// Consumed once a tick, after the shell has read `repaint_requested()` for every surface it
	/// owns.
	void clear_repaint_requests();

	/// @brief The most recent `Popup` action's string id, if any.
	/// @return The string id `apply()` last stored, or 0 if none is pending.
	[[nodiscard]] constexpr uint16_t pending_popup_string() const { return popup_string_; }
	/// @brief The most recent `Popup` action's popup type.
	/// @return The `notify::Notice::popup_type` value `apply()` last stored, or 0 if none is
	///         pending (0 also means "unspecified", per `Action::popup_type`'s own note).
	[[nodiscard]] constexpr uint8_t pending_popup_type() const { return popup_type_; }
	/// @brief Whether the pending popup shows only if no popup is up.
	/// @return The `Action::popup_if_free` of the most recent `Popup` action.
	[[nodiscard]] constexpr bool pending_popup_if_free() const { return popup_if_free_; }
	/// @brief Clear the pending popup string, type and if-free flag together.
	///
	/// Read and cleared by `Notices`; the three are stored and cleared together so a reader
	/// never sees one updated without the other.
	constexpr void clear_pending_popup() {
		popup_string_ = 0;
		popup_type_ = 0;
		popup_if_free_ = false;
	}

	/// @brief How many events fell off the end of the chain with nothing handling them.
	/// @return The count since construction.
	[[nodiscard]] constexpr uint32_t dropped_events() const { return dropped_; }

private:
	/// @brief The shared chain body: top scene -> `mod_knobs` -> `global_controls` -> `midi_learn`
	///        -> drop, `apply()`d at every step. Used by `route()`
	///        (the latter only once the claim gate has let the event through).
	/// @return True if a step reported `handled`; false once `dropped_` has been incremented.
	bool run_chain(const UiEvent& event, const UiContext& ctx);
	/// @brief The scene @p event goes to: the input top, or the bottom scene for a horizontal or vertical encoder the
	///        input top passes to the root view (`Scene::passes_scroll_to_root`).
	Scene& target_for(const UiEvent& event);

	/// Real surfaces a `Repaint` action can name -- `Main` through `Aux`. `None` is excluded: it
	/// keeps `surfaces.cppm`'s "no surface, never matches" meaning and is never itself a slot (see
	/// `repaint_requested()`); `RepaintAll` is what sets every one of these flags at once.
	static constexpr size_t kSurfaceCount = static_cast<size_t>(SurfaceRole::Aux) + 1;
	// Pins the assumption above to SurfaceRole's actual declaration order (Main, Param0..3, Aux,
	// None) -- reordering the enum would otherwise silently change which surfaces kSurfaceCount
	// covers with no compile error.
	static_assert(static_cast<size_t>(SurfaceRole::None) == kSurfaceCount,
	              "SurfaceRole::None must immediately follow the last real surface");

	SceneStack& stack_;
	Services services_;
	InputLowering& lowering_;

	bool repaint_[kSurfaceCount]{};
	/// `RepaintAll`'s grid half -- see `grid_repaint_requested()`.
	bool grid_repaint_ = false;
	uint16_t popup_string_ = 0;
	uint8_t popup_type_ = 0;
	bool popup_if_free_ = false;
	uint32_t dropped_ = 0;
};

} // namespace deluge::ui::shell
