#pragma once

/// @file
/// @brief `ModKnobs` -- the gold knobs, as a `shell::Service`.
///
/// The one implementation of the gold knobs, for the guest's menus and the root views alike, each shown through its own
/// `KnobPresentation`: the turn, the push, the mod buttons, the indicators and mod LEDs, the centre blink, the mod
/// region, the automation notification and the MIDI-follow feedback. Recorded from `View::modEncoderAction`
/// (`origin/main:src/deluge/gui/views/view.cpp`), `modEncoderButtonAction`, `modButtonAction`,
/// `setKnobIndicatorLevels`, `setModLedStates`, `potentiallyMakeItHarderToTurnKnob` and `setModRegion`; no engine
/// object keeps a gold-knob path of its own.
///
/// @par What the knobs point at, and how they read and write
///
/// The knobs point at a `bind::KnobFocus`: addresses into the song's records, and the view's knob state (the mod
/// region, the song compressor's view). What a knob moves is `bind::knob_assignment` over the records; a value is the
/// `controls::Facts::param_value` fact, or the record's automation at a held region; the position is
/// `ui/controls/knob_math`'s. A turn is a `controls::Sink::write_param` request (the Edit makes what the knob turns and
/// writes a take being recorded); a push and a mod button resolve through the controls library
/// (`controls::resolve_press`, `controls::resolve_section`) into `services/knob_push`'s requests, sent to the sink. The
/// service holds no engine object.
///
/// @par Its ports
///
/// The host installs its port set (`set_ports`) and the song's record (`set_model`). The service reads the knobs'
/// facts (`controls::Facts`), the owners' effects (`bind::TrackFacts`, `bind::SoundFacts`), whether either clock runs
/// (`bind::Transport`) and the follow feedback's automation row (`bind::DeviceSettings`). It writes through
/// `controls::Sink` and `bind::WriteSink`, and sends MIDI follow's feedback through `bind::MidiFeedback`. With no set
/// installed the knobs are unbound: a turn, a push and a mod button do nothing, and nothing is sent. With a set that
/// lacks a port, each read of it answers its default and each write or send through it is skipped.
///
/// @par Why a service in `src/ui/scenes/` and not in `src/ui/shell/`
///
/// `shell::Service` is a shell interface, but `src/ui/shell/**` may not include `ui/scenes/**` or `project/**`
/// (`scripts/layers.toml`'s `shell-includes-outside` rule). The knobs read the song's record (`project::Song`)
/// and act through the scenes' ports (`ui/scenes/bind/`). So the shell's interface is implemented from inside the
/// scenes library, which may see both, as `GlobalControls` and `MidiLearn` do.
///
/// @par Who sends gestures here
///
/// With a menu up, the router: a mod button, a gold-knob turn and a gold-knob push, each only after the top scene has
/// declined it (`ui/shell/router.cppm`'s `route()`), shown through the shell's `GuestKnobPresentation`. With no menu,
/// the root views: `UI`'s base-class hooks (`UI::modEncoderAction`, `UI::modButtonAction`,
/// `UI::modEncoderButtonAction`) call `turn`, `section_button` and `push` through `ports/root_knobs`, shown through the
/// legacy display.
///
/// @par Acceleration
///
/// The turn's acceleration is `InputLowering::calc_next_knob_speed`: legacy's `EncoderAcceleration`, one ramp per gold
/// knob as legacy keeps one per `ContinuousEncoder` (`origin/main:src/deluge/hid/encoders.h`). Legacy's clock is
/// sub-millisecond; the port's is whole milliseconds.
///
/// @par The view LEDs
///
/// AFFECT ENTIRE, CLIP and SESSION are chosen first by where the knobs point (the song or a clip), so `leds()` declares
/// them too, from the root view's answers (`bind::ViewLeds`); a root scene that shows them its own way declares over
/// them. The VU-meter sidebar is the root views' question, not the knobs'.
///
/// @note **Not inert before it is bound.** `leds()` drives the eight mod LEDs every frame and, with no bound
///       owner, clears both gold knobs' indicator levels to 0 (`declare_indicators`). Installing the service takes
///       those LEDs from legacy whether or not a `ModTarget` is set.
///
/// @warning **No wall clock.** `Service::tick(now_ms, dt_ms)` is the only place a clock arrives; the `set_*` entry
///          points use the last `now_ms` the service was ticked with.

#include "base/notify/dirty_set.h"
#include "effects/state.h"
#include "project/note_address.h"
#include "project/owner_key.h"
#include "project/owner_plugin.h"
#include "project/param_notices.h"
#include "ui/controls/board.h"
#include "ui/scenes/bind/knob_focus.h"
#include "ui/scenes/bind/ports/indicators.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/services/guest_knob_presentation.h"
#include "ui/scenes/services/knob_presentation.h"
#include "ui/scenes/services/mod_target.h"

import std.compat;
import deluge.base.contract;
import deluge.instruments.classic.patch;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.shell.gesture;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.scene;
import deluge.ui.shell.scene_stack;
import deluge.ui.shell.service;
import deluge.ui.shell.input_lowering;

using namespace deluge::site::literals;

namespace deluge::ui::scenes::bind {
struct Ports;
}

namespace deluge::project {
struct ParamAddress;
class Song;
} // namespace deluge::project

namespace deluge::ui::scenes::services {

struct PushInputs;

/// @brief The two gold knobs: what they point at, what turning, pushing and their mod buttons do, and how fast.
class ModKnobs final : public deluge::ui::shell::Service {
public:
	/// @param popup    The value popup the shell's presentation shows through.
	/// @param stack    The scene stack it pushes that popup onto.
	/// @param lowering The input lowering it reads acceleration from and backdates the "last turned" clock on.
	/// @param board    The board the knobs and mod buttons are on: its map turns each physical control into the section
	///                 or slot it drives, and its counts bound them. At most `KnobPresentation::kKnobCount` slots.
	ModKnobs(const ModKnobs&) = delete;
	ModKnobs& operator=(const ModKnobs&) = delete;
	ModKnobs(overlay::ParamPopupScene& popup, deluge::ui::shell::SceneStack& stack,
	         deluge::ui::shell::InputLowering& lowering, const deluge::ui::controls::Board& board)
	    : stack_(stack), lowering_(lowering), board_(board), guest_(popup, stack) {
		deluge::contract::check(board.slots <= KnobPresentation::kKnobCount, "E-board"_f);
	}

	/// @brief The board the knobs and mod buttons are on: a caller mapping a physical control for them maps it through
	///        this one.
	/// @return The board.
	[[nodiscard]] const deluge::ui::controls::Board& board() const { return board_; }

	/// @name What the knobs point at
	/// @{

	/// @brief The port set the knobs read, write and send through: the knobs' facts and sink, the track and sound
	///        facts, the write sink, the transport, the device's settings and MIDI follow's feedback. The set is not
	///        owned and must outlive the service's use of it.
	/// @param ports The set, or null for none: the knobs are unbound.
	void set_ports(const deluge::ui::scenes::bind::Ports* ports) { ports_ = ports; }
	/// @return What was last passed to `set_ports`.
	[[nodiscard]] const deluge::ui::scenes::bind::Ports* ports() const { return ports_; }
	/// @brief The record of the song the knobs resolve against: what each knob moves, its mode and the push's table.
	///        Not owned.
	/// @warning A stale record makes every knob resolve against the wrong song; update it whenever the song changes.
	/// @param model The song's record, or null before one exists: the knobs are unbound.
	void set_model(const deluge::project::Song* model) { model_ = model; }

	/// @brief Point the knobs at @p focus -- `View::setActiveModControllableTimelineCounter` and
	///        `setActiveModControllableWithoutTimelineCounter`. The mod region is kept.
	/// @param focus              What the knobs point at.
	/// @param send_midi_feedback Re-send the learned params' CCs, whose values may have changed.
	void set_focus(const bind::KnobFocus& focus, bool send_midi_feedback = true);
	/// @brief A call to main's `View::setModLedStates`: the next declaration restarts the blinks it declares (the VU's
	///        mod LED, CLIP, SESSION), as each `blinkLed` there restarted the phase every LED on its rate shares. A new
	///        focus and a mode change make one; the host makes the others. (A blink that begins restarts its phase on
	///        the shell anyway: this is for the calls that found the LED already blinking.)
	/// @param at_ms When the call was, on the shell's clock, if between ticks; none for the next tick's clock. The
	///              last call's time is the phase's, as the last `blinkLed`'s is.
	void rewrite_leds(std::optional<uint32_t> at_ms = std::nullopt) {
		leds_rewritten_ = true;
		leds_rewritten_at_ = at_ms;
	}

	/// @brief A track's type changed or was shown with a blink (main's `View::drawOutputNameFromDetails` with
	///        `doBlink`): its type LED blinks, the other type LEDs go out, and KEYBOARD, SCALE and CROSS-SCREEN show
	///        the clip. Declared from then on, under any scene that declares those LEDs itself, until a root view's
	///        focus puts them out (@ref view_leds_out) or the next type change.
	void show_output_type(const bind::OutputTypeLeds& leds) {
		output_type_ = leds;
		output_type_restart_ = true;
	}
	/// @brief A root view's focus puts out every LED of the last type change, its blink included, as main's song view
	///        (`SessionView::setCentralLEDStates`) and arrangement (`ArrangerView::setLedStates`, `focusRegained`)
	///        do: a clip view after it that declares no type LED shows none.
	void view_leds_out() { output_type_.reset(); }

	/// @brief Set the region automation is read and written at -- `View::setModRegion`. A held
	///        region on a stopped clip grabs its params' values from @p pos.
	/// @param pos         The region's start; `0xFFFFFFFF` (legacy's default) is "at the playhead".
	/// @param length      The region's length; 0 for none.
	/// @param row         The held note's row.
	void set_mod_region(uint32_t pos = 0xFFFFFFFF, uint32_t length = 0,
	                    std::optional<project::NoteRowAddress> row = std::nullopt);

	/// @brief The mod button the knobs follow -- `View::getModKnobMode` (`origin/main:src/deluge/gui/views/view.cpp`).
	/// @return The mode, or -1 with no focus (or a CV track's, which has no modes).
	int32_t mode() const;

	/// @return What the knobs point at.
	[[nodiscard]] const bind::KnobFocus& focus() const { return focus_; }

	/// @brief Take the knobs off whatever they are on. The mod region, the compressor view and the VU meter stay.
	void release();

	/// @brief Close the compressor view: a new song opens out of it.
	void reset_comp() { focus_.comp = {}; }

	/// @brief Open the compressor view at @p comp, or close it.
	void set_comp(const ui::controls::CompView& comp) { focus_.comp = comp; }

	/// @brief Show the song's VU meter on the sidebar, or not.
	void set_vu_meter(bool on) { focus_.vu_meter = on; }

	/// @brief Show @p param at @p knob_pos in the value popup on the shell's stack, as a turn of it would: what MIDI
	///        follow's write shows.
	void show_followed(const deluge::project::PluginParam& param, int32_t knob_pos, uint32_t now_ms);

	/// @brief Show @p turn's value popup on the shell's stack: the root views' turns, which reach the knobs outside
	///        the shell's routing, show it here.
	/// @return Whether it redrew: the popup then asks for its own frame, and the caller wakes the shell.
	bool show_value_popup_on_shell(const ModTurn& turn, deluge::instruments::classic::patch::PatchSource source1,
	                               deluge::instruments::classic::patch::PatchSource source2,
	                               const overlay::PopupContext& context, uint32_t now_ms);

	/// @brief Put back a focus kept earlier, whole: its owner, region, compressor view and VU meter.
	void restore(const bind::KnobFocus& focus) {
		focus_ = focus;
		publish();
	}

	/// @brief Whether what the knobs are on is still kept: nothing the model retired since they were set.
	[[nodiscard]] bool focus_kept() const;

	/// @brief The clip the knobs are on, by id: none for the song, a track with no clip, no focus, or a focus the model
	///        forgot (@ref focus_kept).
	[[nodiscard]] std::optional<uint32_t> clip_id() const;

	/// @brief Whether the knobs are on the clip @p clip_id.
	[[nodiscard]] bool knobs_on_clip(uint32_t clip_id) const;

	/// @brief Whether the knobs are on the kit row whose drum is @p drum_id.
	[[nodiscard]] bool knobs_on_drum(uint32_t drum_id) const;

	/// @brief Whether the knobs are on something of a clip (a track's knobs, a CV track's included), not the song's.
	[[nodiscard]] bool on_clip_context() const;

	/// @brief Whether a held pad's step-edit region holds on the clip @p clip_id: the knobs are on it, with a region.
	[[nodiscard]] bool step_edit_region_holds(uint32_t clip_id) const;

	/// @brief As `step_edit_region_holds(clip_id)`, and on the held note's row @p row.
	[[nodiscard]] bool step_edit_region_holds(uint32_t clip_id, const project::NoteRowAddress& row) const;

	/// @brief The held region's start, or 0xFFFFFFFF for none (an automation's "current value" position).
	[[nodiscard]] uint32_t mod_pos() const { return focus_.region.pos; }

	/// @brief The held region's length; 0 for none.
	[[nodiscard]] uint32_t mod_length() const { return focus_.region.length; }

	/// @brief What a focus request does: put the knobs on the clip @p clip_id and refresh what shows them. The host
	///        installs it, as only it can read the clip.
	using FocusRequestHandler = std::function<void(uint32_t clip_id)>;
	/// @brief Install @p handler; with none, a focus request is dropped.
	void set_focus_request_handler(FocusRequestHandler handler) { focus_request_handler_ = std::move(handler); }

	/// @brief The owner the render matches automation against, for a focus; the host installs it, as a take the
	///        arrangement records is named by its own clip there. With none, the focus's own owner.
	using OwnerResolver = std::function<std::optional<project::OwnerKey>(const bind::KnobFocus& focus)>;
	/// @brief Install @p resolver.
	void set_owner_resolver(OwnerResolver resolver) { owner_resolver_ = std::move(resolver); }

	/// @brief Publish what the knobs are on into `project::edit_keep_alive()`: after each write of the focus, and when
	///        the owner the render matches may have moved (a turn's write made a take's lane). Only the knobs the
	///        firmware shows publish; others keep their focus to themselves.
	void publish();

	/// @brief Make these the knobs the firmware shows, which speak for the UI in `project::edit_keep_alive()`, or not.
	///        Turned on, they publish their focus at once.
	void set_publishing(bool on);

	/// @}

	/// @name Gestures and their state
	///
	/// Each gesture decides here and shows through a `KnobPresentation`: `handle()` passes the shell's own, a root
	/// view its own.
	/// @{

	/// @brief Push context a caller reads from its own button state.
	struct PushContext {
		bool shift = false;     ///< Shift held or latched: the push deletes the knob's automation.
		bool learn = false;     ///< Learn held: the push is a copy or paste, not the knobs'.
		bool mode_held = false; ///< The knobs' mode's mod button is held: its popup is re-shown.
	};

	/// @brief One gold-knob turn (`View::modEncoderAction` in `origin/main:src/deluge/gui/views/view.cpp`), already
	///        accelerated: the turn, then the instrument marked edited on a clip.
	/// @param knob   0 for the lower knob, 1 for the upper.
	/// @param offset The accelerated detents.
	/// @param now_ms The gesture's clock, which the value popup times out from.
	/// @param out    Where the turn shows.
	void turn(int32_t knob, int32_t offset, uint32_t now_ms, KnobPresentation& out);

	/// @brief One gold-knob push (`View::modEncoderButtonAction` in `origin/main:src/deluge/gui/views/view.cpp`).
	/// @param knob 0 for the lower knob, 1 for the upper.
	/// @param on   Press or release.
	/// @param ctx  The buttons held with it.
	/// @param out  Where the push shows.
	void push(int32_t knob, bool on, const PushContext& ctx, KnobPresentation& out);

	/// @brief One mod button pressed or released (`View::modButtonAction` in
	///        `origin/main:src/deluge/gui/views/view.cpp`): the knobs' mode, the VU-meter toggle, the end of a stutter,
	///        and the button's popup.
	/// @param button 0..7.
	/// @param on     Press or release.
	/// @param out    Where the button shows.
	void section_button(int32_t button, bool on, KnobPresentation& out);

	/// @brief One mod button, shown through the shell's presentation.
	/// @param which_button 0..7.
	/// @param on           Press or release.
	/// @note This drives the shell's presentation outside `handle()`, which nothing then asks for its `Result`: any
	///       action the press owes waits there for the next `handle()` to return it. A mod button owes none today
	///       (its popups are notices, and the frame redeclares its LEDs), so a caller that needs the actions goes
	///       through `handle()` instead.
	void mod_button_action(int32_t which_button, bool on) { section_button(which_button, on, guest_); }

	/// @brief Show what `handle()` takes while the root view takes input through @p presentation, rather than the
	///        shell's; null for the shell's throughout.
	void set_root_presentation(KnobPresentation* presentation) { root_presentation_ = presentation; }

	/// @brief What knob @p knob's indicator reads.
	/// @param knob 0 for the lower knob, 1 for the upper.
	/// @return What it reads; with no song, a default that declares nothing (`indicator_level`).
	[[nodiscard]] ModIndicatorInfo indicator_info(int32_t knob) const;

	/// @brief The address knob @p knob turns, if it turns a param (clip view's automation copy and paste).
	/// @param knob 0 for the lower knob, 1 for the upper.
	/// @return The address; none with no focus, or for a knob on a setting or on nothing.
	[[nodiscard]] std::optional<project::ParamAddress> knob_address(int32_t knob) const;

	/// @brief Is the VU meter shown? (the focus's), which pressing the selected mod button 0 outside a clip minder
	///        toggles; its one effect here is the blinking volume mod LED.
	[[nodiscard]] bool display_vu_meter() const { return focus_.vu_meter; }

	/// @}

	/// @name `shell::Service`
	/// @{
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ctx) override;
	/// @brief Takes the model's facts: a focus request and a forgotten focus (`Dirty::ModTarget`), a param MIDI
	///        follow wrote (`Dirty::ParamAutomation`), whose popup the next `tick` shows, and played automation's
	///        notice
	///        (`Dirty::PlayedAutomation`), which the next `tick` takes. Only the knobs the firmware shows take the
	///        last two.
	void on_model_changed(const deluge::base::notify::DirtySet& dirty) override;
	/// @brief Declare the eight mod LEDs and the two gold-knob indicator columns, from the focus every tick.
	void leds(deluge::ui::widgets::core::LedFrame& frame) override;
	void tick(uint32_t now_ms, uint32_t dt_ms) override;
	std::optional<uint32_t> next_timer() const override;
	/// @return A MIDI track's knob choosing its CC.
	[[nodiscard]] shell::Gestures gestures() const override {
		shell::Gestures held;
		held.set(shell::Gesture::SelectingMidiCc, selecting_cc_);
		return held;
	}
	/// @}

	/// @name Observable state
	/// @{
	/// @brief Is knob @p which_encoder inside its centre blink's flash? At most one knob blinks at a time
	///        (`indicator_leds::isKnobIndicatorBlinking` (`origin/main:src/deluge/hid/led/indicator_leds.h`)).
	bool indicator_blinking(int32_t which_encoder) const;
	/// @brief Whether the song compressor's meter runs: the song's knobs on the compressor mode, its view editing.
	[[nodiscard]] bool metering() const;
	/// @brief A level set on the metered knob: the meter holds off for @ref kMeterHoldMs and shows the knob's level.
	void hold_meter();
	/// @brief Each tick: the meter read when due, as the song views' graphics routine reads it.
	void read_meter();
	/// The knob the meter shows on, the knob mode it runs in, how often it reads and how long a set level holds it.
	static constexpr int32_t kMeterKnob = 1;
	static constexpr int32_t kCompressorMode = 4;
	static constexpr uint32_t kMeterReadMs = 5 * deluge::ui::shell::kGraphicsRoutineMs;
	static constexpr uint32_t kMeterHoldMs = 500;
	/// @brief Is a show of what played automation moved owed (`bind::PlayedAutomation::show`)?
	bool automation_display_pending() const { return automation_display_ms_.has_value(); }
	/// @brief Would that show also re-level the knobs' indicators?
	bool automation_updates_mod_levels() const { return automation_updates_mod_levels_; }
	/// @}

	/// @brief One knob's indicator level -- the arithmetic half of `View::setKnobIndicatorLevel`
	/// (`origin/main:src/deluge/gui/views/view.cpp`).
	struct IndicatorLevel {
		/// False where legacy reads an uninitialised position (see `ModIndicatorInfo`).
		bool declared = false;
		/// The level legacy hands
		/// `indicator_leds::setKnobIndicatorLevel` (`origin/main:src/deluge/hid/led/indicator_leds.h`), truncated where
		/// legacy truncates it.
		uint8_t level = 0;
		bool bipolar = false;
	};
	/// @param info       What the knob reads.
	/// @param stuttering A stutter is playing.
	static IndicatorLevel indicator_level(const ModIndicatorInfo& info, bool stuttering);

private:
	/// @brief The clip the focus names, by id, kept or not: what @ref publish publishes.
	[[nodiscard]] std::optional<uint32_t> focused_clip_id() const;

	/// @brief The turn itself: the comp arm's setting, or the param's write, popup, feedback and centre blink.
	void turn_knob(int32_t which_encoder, int32_t offset, uint32_t now_ms, KnobPresentation& out);
	/// @brief The value popup's patch sources and owner context for @p turn, handed to @p out.
	void show_popup(const ModTurn& turn, uint32_t now_ms, KnobPresentation& out);
	/// @brief main's `View::potentiallyMakeItHarderToTurnKnob`: blink the indicator at a centred position of a param
	/// that
	///        shows its middle; stop the blink otherwise.
	void potentially_make_it_harder_to_turn_knob(int32_t which_encoder, const ModTurn& turn);
	/// @brief Let both knobs go from any centre they are held at, here and on the board's encoders
	///        (`View::clearModEncoderCenterHolds`).
	void release_centres();
	/// @brief Declare both knob indicator columns -- `View::setKnobIndicatorLevels`.
	void declare_indicators(deluge::ui::widgets::core::LedFrame& frame);
	/// @brief The param a knob turn reports to MIDI follow: which param in its plugin, where it is and the knob's new
	///        position.
	struct TurnedParam {
		deluge::project::PluginParam param;           ///< The param the knob turned, in its plugin.
		const deluge::project::ParamAddress& address; ///< The param the knob turned.
		int32_t knob_pos;                             ///< The knob's new position, -64..64.
	};
	/// @brief `View::sendMidiFollowFeedback`, through the installed `bind::MidiFeedback`.
	/// @param param         The param the knob turned, or nullopt for the no-param form of the feedback.
	/// @param is_automation Whether the feedback reports automation.
	void send_midi_follow_feedback(const std::optional<TurnedParam>& param, bool is_automation);
	/// @brief Take played automation's notice (`project::take_param_automation`): arm the show and the feedback, 25ms
	///        on from @p now_ms, unless the notice is only the closed sound menu's.
	void take_played_automation(uint32_t now_ms);
	/// @brief Whether the knobs have a song's record and a port set to act on.
	bool bound() const;
	/// @brief Whether MIDI follow sends back the values a followed param's automation plays: the device's
	///        `midiFollow/feedback/automation` row is not DISABLED. With no device port, the row's default (DISABLED).
	[[nodiscard]] bool feedback_automation_on() const;
	/// @brief The focus's owner's effect settings: a sound's own, or its chain's; null for none.
	const effects::EffectStates* owner_effects() const;
	/// @brief A stutter-rate knob on the focus's owner is quantized.
	bool owner_stutter_quantized() const;
	/// @brief The gesture's context a push or a mod button's popup reads.
	/// @param mode_held The knobs' mode's mod button is held.
	PushInputs push_inputs(bool mode_held) const;

	/// @brief Whether the UI's mode is one the mod buttons are offered in (`UiFacts::mod_buttons_in_range`); true with
	///        no UI facts.
	[[nodiscard]] bool mod_buttons_in_range() const;

	deluge::ui::shell::SceneStack& stack_;
	deluge::ui::shell::InputLowering& lowering_;
	const deluge::ui::controls::Board board_;                ///< what the knobs and buttons are on
	const deluge::ui::scenes::bind::Ports* ports_ = nullptr; ///< the installed ports, or null for none
	const deluge::project::Song* model_ = nullptr;           ///< the song's record, or null for none
	/// What the knobs point at.
	bind::KnobFocus focus_{};
	FocusRequestHandler focus_request_handler_;
	/// A param MIDI follow wrote, which the next `tick` shows.
	std::optional<project::FollowedWrite> followed_;
	OwnerResolver owner_resolver_;
	/// What @ref publish last published: the owner, the clip and the drum.
	std::optional<project::OwnerKey> published_owner_;
	std::optional<uint32_t> published_clip_;
	std::optional<uint32_t> published_drum_;
	/// Whether these are the knobs the firmware shows, which publish (@ref set_publishing).
	bool publishing_ = false;
	/// A knob's centre blink: which knob, its param's polarity and when it began, the phase origin of its flash.
	/// One at a time, as `indicator_leds` (`origin/main:src/deluge/hid/led/indicator_leds.h`)'
	/// `whichLevelIndicatorBlinking`.
	struct IndicatorBlink {
		int32_t knob = 0;
		bool bipolar = false;
		uint32_t start_ms = 0;
	};
	std::optional<IndicatorBlink> blink_;
	/// The song compressor's meter on the upper knob's indicator
	/// (`indicator_leds::setMeterLevel` (`origin/main:src/deluge/hid/led/indicator_leds.h`)): the level it last read,
	/// when it reads next, and until when a level set on that knob holds it off (`METER_INDICATOR_BLINK`).
	std::optional<uint8_t> meter_;
	std::optional<uint32_t> meter_due_ms_;
	std::optional<uint32_t> meter_held_until_ms_;
	/// The last type change's LEDs (@ref show_output_type), and whether its blink starts again from lit.
	std::optional<bind::OutputTypeLeds> output_type_;
	bool output_type_restart_ = false;
	/// `rewrite_leds` was asked for since the last declaration, and when.
	bool leds_rewritten_ = false;
	std::optional<uint32_t> leds_rewritten_at_;
	/// A MIDI track's knob (@ref selecting_knob_) is choosing its CC, which the next mod button ends.
	bool selecting_cc_ = false;
	/// The knobs a board turn left held at a centred param's middle: the next turn spends its first edge there.
	std::array<bool, KnobPresentation::kKnobCount> centre_holds_{};
	/// Whether the turn being made came from the board's encoder, which holds at a centre; a learned MIDI knob's does
	/// not.
	bool turning_raw_{false};
	int32_t selecting_knob_ = 0;
	/// The last clock `tick()` or `handle()` saw.
	uint32_t now_ms_ = 0;
	/// The shell's presentation, which `handle()` shows through and whose blink state `leds()` declares.
	GuestKnobPresentation guest_;
	/// `set_root_presentation`'s.
	KnobPresentation* root_presentation_ = nullptr;
	/// @brief Where `handle()` shows what it takes now: the root view's presentation while that view takes input and
	///        one is set, the shell's otherwise.
	[[nodiscard]] KnobPresentation& presentation_now();
	/// Played automation posted a notice (`Dirty::PlayedAutomation`), which the next tick takes.
	bool automation_noticed_ = false;
	std::optional<uint32_t> automation_display_ms_;
	bool automation_updates_mod_levels_ = false;
	std::optional<uint32_t> automation_feedback_ms_;
	static constexpr uint32_t kAutomationTimerMs = 25;
};

} // namespace deluge::ui::scenes::services
