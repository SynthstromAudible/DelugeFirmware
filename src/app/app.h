#pragma once

/// @file
/// @brief `deluge::app::App`: the application's one object, owning the UI's services over the shell they serve.

#include "ui/scenes/services/edit_presenter.h"
#include "ui/scenes/services/follow.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/load_save_presenter.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/mod_knobs.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/shell.h"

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

	/// @brief Put the services into the shell and hand the scenes the ones they ask for. Safe to repeat: the shell
	///        re-seats its slots together (`Shell::set_services`).
	void install_services();

	/// @brief The shell the services serve.
	[[nodiscard]] deluge::ui::shell::Shell& shell() { return shell_; }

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
	deluge::ui::shell::Shell& shell_;
	deluge::ui::scenes::services::MidiLearn learn_;
	deluge::ui::scenes::services::ModKnobs knobs_;
	deluge::ui::scenes::services::GlobalControls controls_;
	deluge::ui::scenes::services::LoadSavePresenter load_save_;
	deluge::ui::scenes::services::EditPresenter edits_;
	deluge::ui::scenes::services::NoteEditSession note_edits_;
	deluge::ui::scenes::services::Follow follow_;
};

} // namespace deluge::app
