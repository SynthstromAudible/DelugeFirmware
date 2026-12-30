#include "app/hosts.h"

#include "app/guest.h"
#include "app/root_view.h"
#include "app/ui_host.h"
#include "gui/ui/legacy_ui_modes.h"
#include "ports/note_edit_seam.h"
#include "ports/view.h"
import std.compat;

namespace deluge::app {
namespace {

/// @brief The root is about to change: the outgoing root's note surface goes with it, and the incoming clip view takes
///        its own as it opens.
void give_up_root_surface() {
	if (const std::optional<ports::note_edit::Surface> root = ports::note_edit::root_surface()) {
		ports::note_edit::give_up(*root);
	}
}

/// @brief The guest is open or not, and the engine hears of it.
void set_guest_open(bool open) {
	guest().set_open(open);
	gui::ui::send_engine_decisions();
}

/// @brief Whichever host is current now takes the focus again.
void current_host_regains_focus() {
	switch (const std::optional<Host> current = ui_host().current_host(); current.value_or(Host::Root)) {
	case Host::Guest:
		guest().focus_regained();
		break;
	case Host::Root:
		if (current) {
			root_focus_regained();
		}
		break;
	}
}

} // namespace

bool change_root(ports::view::RootKind kind) {
	if (!ui_host().has_root_scene(kind)) {
		return false;
	}
	give_up_root_surface();
	set_guest_open(false);

	cancel_wake();
	(void)open_root_view(kind);
	// What PLAY starts from follows the shell's root, which the view's opening moved.
	gui::ui::send_play_target();

	ports::view::redraw_screen();
	return true;
}

void seat_root(ports::view::RootKind kind) {
	give_up_root_surface();
	ui_host().seat_root(kind, false);
	set_guest_open(false);
	gui::ui::send_play_target();
}

void seat_root_beneath(ports::view::RootKind kind) {
	give_up_root_surface();
	ui_host().seat_root(kind, true);
	gui::ui::send_engine_decisions();
	gui::ui::send_play_target();
}

bool open_guest() {
	const bool was_open = guest().is_open();
	set_guest_open(true);

	cancel_wake();
	const bool opened = guest().opened();
	if (!opened) {
		set_guest_open(was_open);
		current_host_regains_focus();
	}
	ports::view::redraw_screen();
	return opened;
}

void guest_closed() {
	if (!guest().is_open() || !ui_host().root_kind()) {
		return;
	}
	set_guest_open(false);

	cancel_wake();
	root_focus_regained();
	ports::view::redraw_screen();
}

void tick_current_host() {
	switch (const std::optional<Host> host = ui_host().current_host(); host.value_or(Host::Root)) {
	case Host::Guest:
		guest().tick();
		break;
	case Host::Root:
		if (host) {
			tick_root();
		}
		break;
	}
}

void run_root_frame() {
	if (ui_host().current_host() == Host::Root) {
		root_frame();
	}
}

void take_down_uis() {
	guest().uis_taken_down();
	ui_host().take_down_scenes();
	guest().set_open(false);
	gui::ui::send_play_target();
	give_up_root_surface();
	gui::ui::send_engine_decisions();
	(void)ports::view::take_screen_redraw(); // nothing is up to redraw
}

} // namespace deluge::app
