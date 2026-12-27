#pragma once
/// @file
/// @brief The keyboard view: the clip on screen played from the pads through one of seven layouts, with two sidebar
///        columns of controls, as a root scene.
///
/// A press reaches the scene at once (`claims_live_pad`), the layout turns the held pads into notes, and the scene
/// starts and stops the difference through `bind::ClipNotes`, which sounds and records them as MIDI input does. The
/// clip's keyboard state (layout, scrolls, columns) is read through `bind::KeyboardFacts` and written back through
/// `bind::ClipEdits` after each gesture that changes it; it files no undo step. The buttons the keyboard does not take
/// go to `services::ClipControls`, the instrument clip screen's.

#include "base/notify/dirty_set.h"
#include "project/clip_address.h"
#include "project/keyboard_state.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/keyboard/columns/sidebar.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/layouts/basic.h"
#include "ui/scenes/keyboard/layouts/chords.h"
#include "ui/scenes/keyboard/layouts/velocity_drums.h"
#include "ui/scenes/keyboard/notes.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_controls.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/note_keyboard.h"
#include "ui/views/grid/playhead.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/oled/frame.h"

import std.compat;

namespace deluge::project {
class Song;
}

namespace deluge::ui::scenes::keyboard {

/// @brief The keyboard's scene kind: `FirstApp + 15` (`registry.h`).
inline constexpr shell::SceneKind kKeyboardSceneKind =
    static_cast<shell::SceneKind>(static_cast<uint8_t>(shell::SceneKind::FirstApp) + 15);

class KeyboardScene final : public RootScene {
public:
	/// @brief Open on the current clip: its layout made valid for its kind, the scroll put in range.
	void open(std::optional<project::ClipAddress> clip, const project::Song* model) override;
	void set_ports(const bind::Ports* ports) {
		ports_ = ports;
		controls_.set_ports(ports);
	}
	/// @return The ports it runs over, none before they are set.
	[[nodiscard]] const bind::Ports* ports() const { return ports_; }
	void set_global_controls(services::GlobalControls* controls) { global_controls_ = controls; }
	/// @brief The clip current when the view was last opened: the root host reopens the scene when it changes.
	[[nodiscard]] const std::optional<project::ClipAddress>& clip() const { return clip_; }
	/// @brief Nothing: the view has no timeline scroll or zoom to restore (the root host's contract).
	void navigation_restored() {}
	/// @brief A UI over the view closed: the whole screen is the view's again, the clip's line with it.
	void on_resume() override { name_only_ = false; }
	/// @brief The clip's instrument changed (legacy's `checkNewInstrument`): the DX column follows a DX7 synth.
	void instrument_changed(bool synth, bool dx);

	/// @name What the code outside the view asks of it (legacy's `KeyboardScreen` members its callers keep).
	/// @{
	/// @brief Let go of every held pad, ending its notes (`exitAuditionMode`).
	void exit_audition();
	/// @brief The song's scale or root changed under the view: the layout's colours again (`onScaleChanged`).
	void scale_changed();
	/// @brief The clip's kind may have changed: a layout it can show, and the scale mode that layout needs
	///        (`completeLayoutRefresh`).
	void refresh_layout();
	/// @brief The view opened behind something else: the clip marked as on the keyboard and the scroll put in range
	///        (`openedInBackground`).
	void opened_in_background();
	/// @}
	/// @brief Forget the held pads and notes, as a fresh boot finds the scene.
	void reset();

	[[nodiscard]] shell::SceneKind kind() const override { return kKeyboardSceneKind; }
	/// @return Auditioning from a pad's note sounding until the last pad lets go.
	[[nodiscard]] shell::Gestures gestures() const override {
		shell::Gestures held;
		held.set(shell::Gesture::Auditioning, audition_sounded_);
		return held;
	}
	[[nodiscard]] RootFacts root_facts() const override;
	void root_focus_regained() override;
	/// @brief Every pad plays or sets something the moment it is pressed: the main pads notes, the sidebar a column.
	[[nodiscard]] bool claims_live_pad(uint8_t x, uint8_t y) const override {
		(void)y;
		return x < kWidth + kSidebarWidth;
	}
	void render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) override;
	void render_grid(widgets::grid::GridFrame& frame) override;
	void leds(widgets::core::LedFrame& frame) override;
	shell::Result handle(const shell::UiEvent& event, const shell::UiContext& ctx) override;
	bool on_enter(const shell::SceneId& id) override;
	void on_model_changed(const base::notify::DirtySet& dirty) override;
	[[nodiscard]] bool occludes_grid() const override { return true; }
	/// @brief Every frame while the recording tick square shows: it may move on any frame, as legacy's
	///        `graphicsRoutine` hands it over every frame.
	[[nodiscard]] bool frame_driven() const override;

	/// @brief The pads as drawn now (a spec reads it).
	[[nodiscard]] views::grid::NoteKeyboardPads present_pads();
	/// @brief The current clip's pads before the view opens on it, for the transition into the view: its scroll put
	///        in range and its colours worked out, nothing stored.
	[[nodiscard]] views::grid::NoteKeyboardPads transition_pads();
	/// @brief The recording tick square: the top row's, red while recording linearly, as the play cursor setting
	///        shows it (legacy's `graphicsRoutine`).
	[[nodiscard]] views::grid::Playhead present_playhead() const;
	/// @brief The notes the held pads play now.
	[[nodiscard]] const NotesState& notes() const { return notes_; }

private:
	/// @brief Re-read the clip and its keyboard state, and bind the layouts to them. False with no instrument clip.
	bool refresh(const shell::UiContext* ctx);
	/// @brief Write the keyboard state back if a gesture changed it.
	void store();
	[[nodiscard]] Layout& layout();
	shell::Result pad(uint8_t x, uint8_t y, bool on, const shell::UiContext& ctx);
	/// @brief The layout's notes from the held pads (legacy's `evaluateActiveNotes`).
	void evaluate();
	/// @brief Start and stop what changed since the last evaluation (legacy's `updateActiveNotes`).
	void play_changes();
	void select_layout(int8_t offset);
	void enter_scale_mode(std::optional<int8_t> root);
	void exit_scale_mode();
	shell::Result turn(const shell::UiEvent& event, const shell::UiContext& ctx);
	shell::Result button(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief SCALE: refused on a kit; a tap toggles scale mode, a hold lets a pad set the root and SELECT turn the
	///        root or (pressed) the scale; with SHIFT in scale mode, the scale list.
	shell::Result scale_button(bool on, const shell::UiContext& ctx);
	/// @brief Let go of every held pad, ending their notes.
	void release_pads();
	/// @brief The first note pressed while SCALE is held: the song's root, or scale mode entered on it.
	void scale_root_from_pad();
	[[nodiscard]] bool auditioning() const { return notes_.count != 0; }
	/// @brief Whether nothing but playing pads is going on (legacy's `padActionUIModes`: none, auditioning, the
	///        count-in), so a scroll re-plays the held pads and SHIFT reaches the layout.
	[[nodiscard]] bool pads_only() const { return !scale_held_; }

	/// @brief Bind the sidebar to the state, the ports and the modifiers of @p ctx (null: keep the last ones).
	void bind_sidebar(const shell::UiContext* ctx);

	const bind::Ports* ports_ = nullptr;
	services::GlobalControls* global_controls_ = nullptr;
	const project::Song* model_ = nullptr;
	std::optional<project::ClipAddress> clip_;
	Sidebar sidebar_;
	bool shift_ = false;
	bool affect_entire_ = false;
	services::ClipControls controls_;
	LayoutContext ctx_{};
	project::KeyboardState state_{};
	project::KeyboardState stored_{};
	std::array<PressedPad, kMaxPressedPads> pressed_{};
	NotesState notes_{};
	NotesState last_notes_{};

	IsomorphicLayout isomorphic_;
	InKeyLayout in_key_;
	PianoLayout piano_;
	ChordKeyboardLayout chord_;
	ChordLibraryLayout chord_library_;
	VelocityDrumsLayout drums_;
	NornsLayout norns_;
	/// @brief The layouts in `project::KeyboardLayout`'s order.
	std::array<Layout*, 7> layouts_{&isomorphic_, &in_key_, &piano_, &chord_, &chord_library_, &drums_, &norns_};

	bool keyboard_held_ = false; ///< KEYBOARD down: SELECT cycles the layout
	bool keyboard_used_ = false; ///< KEYBOARD's hold did something, so its release does not leave
	/// CLIP's LED once CLIP has been pressed in the view: blinking while the clip's own view is its automation view.
	std::optional<bool> clip_led_blinks_;
	/// A SELECT turn stepped to another preset: the screen shows the output's name alone, as legacy's preset step
	/// draws it, until the view draws its whole screen again (it opens or a UI over it closes) or the instrument
	/// changes.
	bool name_only_ = false;
	bool clip_led_restart_ = false; ///< the blink starts lit now, as legacy's `blinkLed` starts one
	bool x_enc_held_ = false;
	bool scale_held_ = false; ///< SCALE down (legacy's `UI_MODE_SCALE_MODE_BUTTON_PRESSED`)
	/// A held pad's note sounded (a row playing its sequence sounds none), until the last pad lets go or the audition
	/// is ended (`exit_audition`): what the UI holds as an audition.
	bool audition_sounded_ = false;
	bool scale_toggle_ = false; ///< SCALE's release toggles scale mode: nothing else used the hold
	uint32_t scale_pressed_ms_ = 0;
	std::array<uint8_t, kHeight> flashed_ticks_ = [] {
		std::array<uint8_t, kHeight> a{};
		a.fill(widgets::grid::kNoTickSquare);
		return a;
	}(); ///< the PIC's flash latch: each row's square at its last flash
	widgets::core::ScrollText name_scroll_{};
	widgets::core::ScrollText info_scroll_{};
};

/// @brief The scene the registry holds at `kKeyboardSceneKind`.
KeyboardScene& keyboard_scene();

} // namespace deluge::ui::scenes::keyboard
