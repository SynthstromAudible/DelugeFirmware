#pragma once

/// @file
/// @brief `deluge::app::App`: the application's one object, owning the UI's services over the shell they serve.

#include "libdeluge/control_surface.h"
#include "ui/scenes/services/edit_presenter.h"
#include "ui/scenes/services/follow.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/load_save_presenter.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/mod_knobs.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

import std;

namespace deluge::app {

/// @brief The application: the services the scenes act through, built over one shell and installed into it.
///
/// Members are declared in the order their constructors need one another: `GlobalControls` takes the `MidiLearn` the
/// shell also routes to, so the learn comes first. The note edit session and the arrangement follow are state the
/// scenes share rather than services the shell ticks; they are the application's too.
///
/// A spec builds its own over its own shell; the firmware's is `legacy_app()` (`app/composition.h`).
class App {
public:
	/// @brief Build the services over @p shell, whose stack and input lowering they hold.
	/// @param shell The shell the services serve; it outlives the `App`.
	explicit App(deluge::ui::shell::Shell& shell);
	App(const App&) = delete;
	App& operator=(const App&) = delete;
	/// @brief The ports read no board once the app is gone.
	~App();

	/// @brief Put the services into the shell and hand the scenes the ones they ask for. Safe to repeat: the shell
	///        re-seats its slots together (`Shell::set_services`).
	void install_services();

	/// @brief How the pass ticks the shell: the shell's own tick, or a host's that runs it with what surrounds it.
	/// @param fed Whether this pass lowered any of the board's input: a wake can bring none.
	/// @return The shell's deadline after the tick, in milliseconds on the pass's clock; none to wait for input.
	using Tick = std::optional<uint32_t> (*)(deluge::ui::shell::Shell& shell, uint32_t now_ms, bool fed);

	/// @brief One pass of the UI: the board's input lowered into the shell, then a tick.
	/// @param now_ms The clock the pass runs on, in milliseconds.
	/// @return The shell's next deadline, absolute on that clock; none to wait for input (`app/rearm.h`).
	std::optional<uint32_t> ui_pass(uint32_t now_ms);
	/// @brief Tick the shell with @p tick from the next pass on.
	void set_tick(Tick tick) { tick_ = tick; }
	/// @brief What else hears each board event the pass lowers, before the shell does: the board's queue as it comes,
	///        and each run of encoder edges as a `DELUGE_EVENT_ENCODER` event (`x` the encoder's index, `value` its
	///        edges).
	using BoardObserver = void (*)(const DelugeInputEvent& event);
	/// @brief Show every board event to @p observer from the next pass on; null for none.
	void set_board_observer(BoardObserver observer) { board_observer_ = observer; }
	/// @brief A host that takes a pass's board input itself, before the shell lowers any of it.
	/// @return Whether it took this pass's input; the pass then lowers nothing and does not tick.
	using BoardHost = bool (*)(deluge::ui::shell::Shell& shell, uint32_t now_ms);
	/// @brief Ask @p host first on each pass from the next on; null for none.
	void set_board_host(BoardHost host) { board_host_ = host; }
	/// @brief Whether a stem export runs, which the pass asks before it lowers anything: pads and encoders do nothing
	///        meanwhile (`InputLowering::set_exporting`).
	using Exporting = bool (*)();
	/// @brief Ask @p exporting on each pass from the next on; null for never.
	void set_exporting(Exporting exporting) { exporting_ = exporting; }

	/// @brief The shell the services serve.
	[[nodiscard]] deluge::ui::shell::Shell& shell() { return shell_; }

	/// @name The root view
	/// @{
	/// @brief Open the root scene of @p kind as the view, on the song's current clip (`scenes::open_root`).
	/// @return Whether the stack took it; false for a kind with no root scene.
	bool open_root(deluge::ui::shell::SceneKind kind);
	/// @brief As `open_root`, beneath the scenes open over the root rather than in their place: the stack's root is
	///        inserted under them.
	bool open_root_beneath(deluge::ui::shell::SceneKind kind);
	/// @}

	/// @name The services
	/// @{
	[[nodiscard]] deluge::ui::scenes::services::MidiLearn& learn() { return learn_; }
	[[nodiscard]] deluge::ui::scenes::services::ModKnobs& knobs() { return knobs_; }
	[[nodiscard]] deluge::ui::scenes::services::GlobalControls& controls() { return controls_; }
	[[nodiscard]] deluge::ui::scenes::services::LoadSavePresenter& load_save() { return load_save_; }
	[[nodiscard]] deluge::ui::scenes::services::EditPresenter& edits() { return edits_; }
	/// @}

	/// @name What the scenes share
	/// @{
	/// @brief Who holds what for note editing: the clip views' edit pads and the menus' note editors.
	[[nodiscard]] deluge::ui::scenes::services::NoteEditSession& note_edits() { return note_edits_; }
	/// @brief The arrangement's play-cursor follow, read by the arranger's frames and the playback side.
	[[nodiscard]] deluge::ui::scenes::services::Follow& follow() { return follow_; }
	/// @}

private:
	/// @brief The shell's own tick, and its deadline after it.
	static std::optional<uint32_t> shell_tick(deluge::ui::shell::Shell& shell, uint32_t now_ms, bool fed);

	deluge::ui::shell::Shell& shell_;
	Tick tick_ = &App::shell_tick;
	BoardObserver board_observer_ = nullptr;
	BoardHost board_host_ = nullptr;
	Exporting exporting_ = nullptr;
	deluge::ui::scenes::services::MidiLearn learn_;
	deluge::ui::scenes::services::ModKnobs knobs_;
	deluge::ui::scenes::services::GlobalControls controls_;
	deluge::ui::scenes::services::LoadSavePresenter load_save_;
	deluge::ui::scenes::services::EditPresenter edits_;
	deluge::ui::scenes::services::NoteEditSession note_edits_;
	deluge::ui::scenes::services::Follow follow_;
};

} // namespace deluge::app
