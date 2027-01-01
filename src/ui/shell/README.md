# deluge_ui_shell

The shell is the UI's runtime. It owns the scene stack, lowers raw board input into `UiEvent`s,
routes them through the scenes and services, ticks, renders every surface that needs a frame,
derives the LEDs and flushes it all through one hardware seam. It knows nothing about the model or
legacy UIs: scenes (`src/ui/scenes`) supply the behaviour, and a host -- on the firmware, the app's root view or
its guest (`src/app`) -- calls `Shell::tick`. Namespace `deluge::ui::shell`; no allocation on the tick
path, no mutable globals, `snake_case` members, `PascalCase` types, `k` constants.

Each header is its own module, imported as `deluge.ui.shell.<header>`; the board profiles are
`deluge.ui.shell.profiles.deluge` and `.test_board`. `Mirror` and `Screensaver` are partitions of
`deluge.ui.shell.shell` (`shell/mirror.cppm`, `shell/screensaver.cppm`), which re-exports them.

## Layer rules

Over `src/ui/shell/**`, `scripts/layers.toml` holds the include rule (checked by `scripts/check_layers.py`, which
reads an import as an include of the file that declares its module) and
`scripts/check_layer_rules.py` the others:

| row | rule |
|---|---|
| `shell-includes-outside` | include or import only `ui/shell/`, `ui/widgets/`, `ui/gfx/`, `base/`, `libdeluge/`, `midi/` and the standard library -- never `model/`, `gui/`, `hid/`, `io/`, `storage/`, `definitions*`, `board_config.h` |
| `shell-no-clock` | no clock of its own: every deadline runs off the `now_ms` the caller passes, so a spec drives the shell with a fake clock |
| `scenes-no-root-ui` | no legacy root-UI globals (`soundEditor`, `sessionView`, ...) or UI-stack calls (`openUI`, ...) |
| `services-no-oled-timer-claim` | no `Service` claims the OLED in `timer_repaints()` (see Services) |

By convention `board_surfaces.cpp` is the only `.cpp` that includes `libdeluge/display.h` or
`libdeluge/control_surface.h`; the ratchet does not check that.

## Board profile (`ui/shell/profile.cppm`, `profiles/`)

`BoardProfile` is a view over board-owned tables: button matrix, `led_by_button`, encoder roles and
kinds (indexed by `ui::EncoderRole`), OLED roles and per-surface `Style` (indexed by `ui::Style`),
`sidebar_cols`, and the l10n bridge `text`/`error_text`. **Read the bridge only through
`text_or_digits`/`error_text_or_digits`**: a null hook renders the id as digits, never an empty
string. `shell::deluge_profile()` leaves both hooks null because the string table is outside this
layer; the application's `ui::scenes::deluge_profile()` copies it and fills them in.

The Deluge profile numbers `LedId` the same as `ButtonId`, so the Play LED is
`static_cast<LedId>(ButtonId::Play)` and one table serves both. That is the profile's choice, not a
shell requirement.

## Surfaces (`surfaces.cppm`, `board_surfaces.cppm`)

`SurfaceSet` holds up to `kMaxOled` (4) `OledSurface`s, one `GridSurface` and one `LedSurface` in a
fixed pool sized by `build()`. Each surface has a `RepaintGate`; every OLED surface the shell
renders needs a non-null `style`. The sinks (`blit`, `oled_busy`, `send_columns`,
`pad_output_space`, `flash_pad`, `set_led`, `set_indicator`, `flush`) are called
**only from `Shell::flush`**. Two backends:

| backend | sinks go to |
|---|---|
| `BoardSurfaceSet` | libdeluge |
| `uitest::FakeSurfaceSet` (`tests/support/mocks/fake_surfaces.h`) | recorders, so a spec runs the exact flush path |

`DelugeBoard::pad_grid_width` counts main columns only; the sidebar comes from
`BoardProfile::sidebar_cols`, and `GridSurface::pairs` counts column pairs across both (9 on the
Deluge).

## Input (`input_lowering.cppm`, `router.cppm`)

**Lowering.** `InputLowering` owns all input state (held buttons and pads, press times, used-up
presses, the sticky-shift latch, partial detents). `begin_tick`
clears the per-tick state and claims; `end_tick(now_ms)` stamps the tick's clock and assembles the
snapshot every frame reads. The routed FIFO survives `begin_tick`: a late event is delivered on a
later tick, not dropped.

**The tick window.** Input arrives *between* ticks, so the shell opens the window lazily on the first
feed (`on_board_event`, `on_encoder_edges`, `set_sd_busy`) or at `pump_input`, and closes it at the
bottom of `tick()`. A host whose scenes leave without a tick first runs one when `input_pending()`
says input is waiting, so it reaches the scenes it was fed to, then calls `discard_pending_input()`,
which closes the window and drops whatever is left, so nothing fed for them reaches the scenes up next.

| gate | effect | for |
|---|---|---|
| `set_sd_busy`, `Scene::defers_input` | **defers** board events, host pads and encoder edges, and replays them in arrival order on release; held while the host holds it or any stacked scene defers input | legacy's `waitingForSDRoutineToEnd`; a browser waiting on its folder |
| `set_input_lock`, `Action::LockInput` | **drops** every event but `NO_PRESSES`, encoder edges included | the song-load and stem-export bracket only |

The input lock is one global bool with no owner. A scene removed by anything but its own `Result`
cannot release it from `on_exit`, and the device goes deaf, so a scene that wants to ignore input
swallows it in `handle()` instead.

`Shell::route_midi` (MIDI learn) routes synchronously, outside the lowering and its window.

**Live pads.** A root scene's note pads (`Scene::claims_live_pad`) go to it at the press through
`Shell::route_live_pad`, as legacy's `padAction` sounded a note, not at the next tick a busy render
may hold back. A press goes live only when the root takes the input and nothing waits ahead of it:
no event in the tick's window, no card routine holding input, input not locked
(`Shell::live_pad_open`); otherwise it is lowered as any pad, so input keeps its order. A release
follows its press: if the press went live, so does the release, so the note it started ends. The
lowering still records a live pad's level and the sticky-shift rule; it queues no event for it.

**Widget-owned shapes.** The `Select`, `GoldUpper`, `GoldLower`, `Horizontal` and `Vertical` turns,
the select push and `Button{Back}` can be claimed by a widget (`is_widget_owned_shape`). `pump_input`
takes events in arrival order and asks the input-frontmost scene `Scene::owns(event)` for each such
shape: **owned**, it stays in the snapshot for the render and is not routed; **not owned**, it is
`withdraw()`n from the snapshot and routed. Everything else is routed. **Nothing is delivered after
the render.** Once the render owns something this tick, an event that would act now, or a second
press of an owned edge, waits with everything behind it for the next tick (`defer_rest`), so it sees
what came before it applied, as legacy's serial dispatch does. Mismatches between `owns` and what
the widgets claimed are counted in `ownership_audit()`; the scenes-spec runner fails on non-zero.

**Routing.** `Router::route` runs the legacy chain **input-top scene -> `mod_knobs` ->
`global_controls` -> `midi_learn` -> dropped**. `mod_knobs` sees only mod buttons, gold turns and
gold pushes, and only after the scene declined them: legacy's `UI::modEncoderAction`,
`modButtonAction` and `modEncoderButtonAction` forward to `View`, so the current UI has first
refusal. Each `Result` is `apply()`d as it returns; the first `handled` stops the chain. The scene
step uses `SceneStack::input_top()`, the topmost scene that is not `input_transparent()`, so a
popup, console line or working animation never takes the input of what it is drawn over.

## Scenes and the stack (`scene.cppm`, `scene_stack.cppm`)

Scenes are long-lived singletons the application registers once in a `SceneRegistry` indexed by
`SceneKind`; the stack holds pointers, at most `kStackDepth` (8). Kinds `Null` to `Notification` are
the shell's; applications number from `FirstApp` (16) up to `kMaxSceneKinds` (48). An empty stack's
`top()` is `NullScene`, which draws nothing and swallows everything.

**A scene never mutates the stack.** It returns up to 8 `Action`s in a `Result`, applied after the
call returns. The overlay services (`Notices`, `Screensaver`) call `SceneStack` directly; scenes do
not, and no lifecycle hook calls back into the stack.

| `Action::Kind` | effect |
|---|---|
| `Push`, `Replace`, `ReplaceRoot` | `push`, `replace_top` (sideways), `replace_root` |
| `Pop` | pop down to and including `pop_to`; `Null` means "whatever is on top" |
| `Remove` | excise the topmost `pop_to` scene, leaving the rest in place |
| `Popup` | show `popup_string`, resolved through `text_or_digits` |
| `Repaint`, `RepaintAll` | request one OLED surface; every OLED surface **and the grid** |
| `LockInput` | the input lock, above |
| `UseUpSelect` | Select's release does not act |

A scene closing **itself** uses `Remove` with its own kind: a notice overlay may be pushed above it
between render and apply, and `Pop` would take that overlay down too.

Lifecycle (table in `scene_stack.cppm`): `on_enter` may refuse, rolling the operation back.
`on_resume` fires only when `input_top()` changes hands, so a passive layer coming or going
notifies nobody (legacy's `focusRegained`). `replace_root` saves and restores `SceneState` (256
bytes per `SceneKind`, keyed by kind not `arg`, unversioned); `remove` saves but never restores;
`pop` and `replace_top` do neither. `changed_since_last_query()` is set by any operation that ran a
lifecycle hook, and by none that touched nothing.

## Services (`service.cppm`, `notices.cppm`, `shell/screensaver.cppm`)

A `Service` is scene-shaped but never pushed and has no surface: `handle`, `leds`, `tick`,
`next_timer`, `timer_repaints`, all defaulting to nothing. `Services` holds the three routed slots
(`mod_knobs`, `global_controls`, `midi_learn`), each defaulting to `null_service()`. The shell's own
`Notices` and `Screensaver` are ticked and asked for LEDs and timers but not routed to. A service in
two slots is ticked once but routed to once per slot.

The real services (`src/ui/scenes/services/`) are built over the shell's own `stack()` and
`lowering()`, so the application builds the `Shell` with `Services{}`, constructs them, then calls
`Shell::set_services`; re-installing is safe.

`Service::timer_repaints()` defaults to `{false, false}`: a service timer is a wake only. A service
has no stack position, so a claim is honoured unconditionally, and an OLED claim is an unconditional
periodic blit on every panel -- hence the ratchet.

**`Screensaver`** pushes `SceneKind::Screensaver` (the application's `ScreensaverScene`) after
`idle_ms` without input. The first refused push **latches it off** (`screensaver_push_refused()`)
rather than retrying every tick. The host supplies `set_screensaver_idle_ms` on every settings
change, `note_activity` for controls it handled itself, and `set_screensaver_inhibit`. MIDI does not
wake it, as in legacy.

**`Notices`** drains `notify::notices()`: errors and text to `PopupScene`, console lines to
`ConsoleScene`, the working animation to `WorkingScene`, notifications to `NotificationScene`. Popup and banner share one slot and displace each other, as in legacy. Cancels
use `remove`, so a scene pushed above a popup survives it.

## The tick (`shell.cppm`)

`Shell::tick(now_ms)` is the whole UI once, in place of legacy's `doAnyPendingUIRendering`,
`uiTimerManager.routine` (`origin/main:src/deluge/gui/ui_timer_manager.h`), the UI half of `readButtonsAndPadsOnce` and `GRAPHICS_ROUTINE`. Step
numbers match the comments in `Shell::tick`:

1. **Model facts.** Drain `notify::dirty()` (`DirtyConsumer::Shell`, its own copy, so legacy's drain
   never takes a fact first) -> `on_model_changed` on every scene, then the gates: `Oled` -> the
   OLED surfaces; `GridMain`/`GridSidebar`/`ClipContent`/`NoteRows` -> the grid; anything else ->
   both. A bare `SongSwapped` then `replace_root`s to the song hooks' root, if set.
2. **Notices** into the notice scenes.
3. **Input.** `pump_input`: `end_tick`, then route every event in arrival order, leaving owned widget
   shapes for the render. A router-stored `Popup` is shown here.
4. **Time.** `tick_stack`: scenes top-down, stopping below the first `occludes_grid()`, then the
   services. A scene pushed since the last tick gets `dt = 0`. A changed stack re-queries the
   greyout (`SceneStack::topmost_greyout`, legacy's top-down `getUIGreyoutColsAndRows`) and
   requests every gate.
5. **OLED**, per surface, if `gate.needs_frame || widgets_gate || router.repaint_requested(role)`.
6. **Grid**, if `gate.needs_frame || widgets_gate || router.grid_repaint_requested()`. Then clear
   the router's repaint requests and audit ownership.
7. **`after_render()`** once per scene rendered this tick, applied as it goes. A repaint it requests
   arms the gate at a zero deadline, so the next tick happens and draws it.

- **8b. Scene timers**: each stacked scene's `next_timer()` arms the surfaces `timer_repaints()`
  names, only where the scene can paint (at or above `grid_base()` / `oled_lowest(role)`).
- **8c. Service timers**, the same fold, unconditionally.
- **8d. Late facts**: drain the dirty set again; facts raised in `handle`, `tick` or `after_render`
  reach the scenes now and arm their gates for the next tick. Between ticks, `next_wake(now_ms)`
  answers `now_ms` while a fact is pending.

9. **`derive_leds`, `flush`**, then recompute `next_wake()`.

The steps rely on:

- `needs_frame`'s `model_dirty` is always `false`: step 1 already requested exactly the named gates.
- The widgets' gate is evaluated once (it consumes the request) and OR'd into every surface.
- Router repaint requests are cleared **between 6 and 7**: 5 and 6 are their only readers, and step
  7's must survive to the next tick.
- Every absolute deadline compares in difference form, `static_cast<int32_t>(now_ms - deadline) >=
  0`, because the `uint32_t` clock wraps after about 49.7 days.

### What a scene may read, and where

**Focus.** Only `input_top()` is routed to and rendered with `InputMask::all()`; every other layer
renders with `none()`, painting normally but reading 0/false and claiming nothing.

**Covered scenes.** A scene beneath the input-frontmost one renders *covered*
(`ui::FrameInput::covered`): it reads no pads, held pads, shift or held Select. A cover can pass
them down with `Scene::passes_pads_beneath` (the sample browser's context menu types into the
browser's keyboard). Pads go to whoever could read them when the tick's first pad event arrived,
so a press that closes a context menu is not typed into the scene it uncovers. A cover can also give the horizontal
and vertical encoders to the root view with `Scene::passes_scroll_to_root`: the router hands them to the bottom
scene, past anything stacked between (the song menu's MIDI LEARN and SONG MACROS windows scroll the song view under
the menu that opened them); a host whose root view is not a scene hands them to that view.

**A scene reads any one input in at most one render pass per tick.** Reading through a frame *is*
claiming it (`ui/widgets/core/frame_context.cppm`, rule 2), and a scene on two surfaces builds two
`FrameInput`s, so reading `f.turn()` in both `render_oled` and `render_grid` trips
`InputClaims::double_claim`. Read it in the pass that owns it and draw the resulting state on the
other; a scene that needs the raw event on both does not own it and reacts in `handle()`.

### Composition and timers

- **OLED**: walk down from the top while each scene is `oled_transparent(role)`, then draw up --
  `OLED::sendMainImage`'s layering as a per-scene property.
- **Grid**: draw the topmost scene that is not `is_grid_overlay()`, the overlays over it, then the
  greyout at legacy's full strength. Into or out of no greyout it fades over legacy's 300 ms in 50 ms steps; from
  one greyout to another, or where a scene asks (`Scene::greyout_changes_instantly`, the menu's SHIFT overlay over
  every column), it changes at once. Nothing else dims
  what is under an overlay. Notice scenes are grid overlays that paint nothing, so the pads keep
  showing the view, as with legacy's OLED-only popups.
- **Tweens** (`Shell::start_tween`): `Fade`/`ScrollH`/`ScrollV` blend a snapshot toward the live
  grid. `Painted` hands each step to a `TweenPainter`, which draws over the composed grid from what it
  captured, and may chain a `Fade` from its end state before it hears it finished. Both step as legacy's
  pad timer did: a frame holds until a cadence has passed, then shows the time it is drawn, and the next
  step counts from there.
- **Timers**: `Scene::next_timer()` means "repaint me later" -- step 8b arms what
  `timer_repaints()` names, so overriding `next_timer()` is enough for a blink. The default claim is
  `{true, true}`, but `RepaintSurfaces`' members default to `false`, so `{.grid = true}` arms only
  the grid. Claim the OLED only if its content changes on the timer: the grid flush diffs against
  `last_sent`, an OLED surface is blitted whenever it rendered. Zero means "next tick".

## Flush and LEDs (`shell.cppm`, `leds.cppm`, `shell/mirror.cppm`)

`Shell::flush` runs once per tick after the LEDs are derived:

- **OLED**: `blit()` each surface that rendered and is not `oled_busy()`; a busy one keeps
  `blit_pending` for next tick. The `Main` blit feeds `Mirror`, which throttles to one send per
  `min_interval_ms` and redelivers a held-back frame instead of dropping it.
- **Grid**: column pairs diffed against `last_sent`, sent within `pad_output_space() /
  kBytesPerColumnPair` (legacy's guard in `sendOutMainPadColours`, as a per-pair budget). A pair
  skipped for budget arms a repaint deadline so `next_wake()` reports the backlog. This tick's pad
  flashes go out through `flash_pad`.
- **LEDs**: by board LED index (`LedId`'s value), diffed against `last_on`. The shell is the LEDs' only writer: an
  LED nothing declares is off, and one never sent is taken as off already. A knob indicator nothing declares is dark
  by the same rule.

`LedCompose::compose` declares **services first, then the stack bottom to top**; the last writer
wins, so the top scene owns every LED it mentions. `led_is_on` is legacy's blinker table as a pure
function. A `LedState::shared(rate)` blink reads the shell's one phase for that rate (legacy's
`indicator_leds::ledBlinkState` (`origin/main:src/deluge/hid/led/indicator_leds.h`)), restarted by `LedFrame::restart` (legacy's `blinkLed`) and when an
LED starts blinking on it.

## The firmware host

`deluge::app::UiHost` (`app/ui_host.h`) owns the firmware's one `Shell`. Two hosts tick it: the root view
(`app/root_view.h`) while nothing is open over the root scene, and the guest (`deluge::app::Guest`, `app/guest.h`)
while scenes are; `openMenu` (`util/menu_entry.h`) opens the guest.

| shell | host |
|---|---|
| `tick` | `tick_root` or `Guest::tick`, then the host's wake from `next_wake()` with a 1 ms floor (`app/rearm.h`) |
| `on_board_event`, `on_encoder_edges` | the app's ui pass (`App::ui_pass`), and the hosts' arms (`HostForwards`) |
| `route_midi` | `UiHost::route_midi_learn` |
| `set_services` | the real services (`ports/shell_guest_services.h`) |
| `Scene::grid_pad_claim` | unclaimed pads go to the root scene (`ports/shell_pad_forward.cpp`) |

The shell writes the board itself (`BoardSurfaceSet`): the whole stack's grid, its greyout, the OLED and every LED.

**One shell, two hosts.** `deluge::app::UiHost` (`app/ui_host.h`) owns the one `Shell`, its surfaces and its
clock. `Guest` is its guest; the root view (`app/root_view.h`) is whichever root scene sits at the bottom of the
same stack. A menu the guest opens over a root scene goes on top of it and closes back to it, and a pad the menu leaves
reaches the root scene alone (`Shell::route_to_root`). What legacy code asks of the root view by its old names is
answered from the scene's facts (`RootScene::root_facts`, `deluge/ports/root_answers.h`); the scene's part in the
host's steps is its `root_*` hooks, each going to the host through `bind::RootSteps` or the view's own port where it
needs the host's state, and the gold knobs and the mod buttons are `root_knobs`'. What another root asks of a root
scene that is not up (the automation view's arranger context drawing the arranger's sidebar and running its follow)
goes to that scene's own free functions (`deluge/ports/arranger_root.h`). A frame-driven scene
(`Scene::frame_driven`) is woken once a frame (`ShellConfig::frame_ms`, the graphics routine's 15 ms), not every
tick.

**Host-side requests.** A request that is not a scene -- open a legacy view, start a stem export,
claim a sample -- is not an `Action::Kind`, which would put legacy root-UI concepts into the shell.
It reaches the host one of three ways:

1. **A synchronous call**, when the host acts before the scene goes on: a setting's side effect is
   the device port's store (`Ports::device`), made at the write, and the recorder's opening clear of
   the slow flash's tick squares is `Indicators::clear_tick_squares` (`Ports::indicators`).
2. **A service**, when the work ends later: the browser hands its claims, imports, slices, deletes,
   loads and previews to its `BrowserHost` (`ui/scenes/browser/browser_scene.h`), which
   `gui::ui::wireShellBrowserHost` installs from `wireShellGuestServices()`. An answer produced
   while its request is still being performed is held and delivered by `pollShellBrowserHost`
   after the tick, so a refusal cannot re-enter a scene from inside the hook that asked; any
   other answer is delivered when it arrives.
3. **A scene-owned one-slot outbox**, when the host acts after the frame: `MenuScene::take_transition()`
   (`dispatchMenuTransitions`). An outbox announces nothing and overwrites, so the host drains it **after
   `Shell::tick`** and **before any early return** (the close on an empty stack), or the closing tick's record
   strands.

## How to add

- **A scene.** Subclass `Scene`; override `kind()` and `handle()` (return `Result::unhandled()`
  explicitly to ignore input). Draw in `render_oled`/`render_grid`, turn widget responses into
  navigation in `after_render()`, and make `owns()` answer exactly the widget-owned shapes the
  render claims. Declare composition (`is_grid_overlay`, `occludes_grid`, `oled_transparent`,
  `input_transparent`, `pad_regions`, `grid_pad_claim`, `greyout_mask`), any timer
  (`next_timer`/`timer_repaints`) and `save_state`/`restore_state`. Register it under a kind from
  `FirstApp` up.
- **A service.** Subclass `Service`; give it a `Services` slot to be routed to. Leave
  `timer_repaints()` at `{false, false}` unless a surface changes on its timer.
- **A board.** A `BoardProfile` under `profiles/`, with a `Style` for every rendered OLED surface,
  and a `SurfaceSet` backend if the sinks differ.
- **A host request.** A `host_*` call when the host answers at once, a service when the work
  completes later, or a scene-owned outbox drained after the tick, as above -- never an `Action::Kind`.

## Testing

The shell's specs are in `tests/unit/ui/shell/` (`./dbt test unit`). `uitest::FakeSurfaceSet`
records every sink call; `tests/golden/shell/*.pbm` pin the popup at both panel heights and an
overlay's composition. `Shell::state_lines()` is the shell's half of the UI scripts' `.state`
snapshot. At firmware level,
`tests/ui-scripts/app/a02-menu.txt` drives the menu through the whole app (`tests/golden/ui/app/a02-menu`).

## Known gaps

- **Hardware grid scroll.** `SurfaceSet` has no sink for a board's column-shift opcodes, so
  `ScrollH`/`ScrollV` tweens redraw every pair every step.
