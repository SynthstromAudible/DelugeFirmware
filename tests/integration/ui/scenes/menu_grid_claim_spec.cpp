/// @file
/// @brief `deluge::ui::shell::Scene::grid_pad_claim` and `MenuScene`'s override of it -- the
///        declaration and its answers.
///
/// What this pins: that `MenuScene::grid_pad_claim()` answers `ShortcutsOnly` on a sound root and `None` on a settings
/// root -- the port of `SoundEditor::padAction`'s gate (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) -- and that a
/// scene which never overrides the virtual (the context menu, stood in for every scene that does not override it)
/// answers the safe default, `All`.
///
/// What it deliberately cannot see: the routing of an arriving pad (`Shell::take_arriving_pad` and `Shell::claims_pad`
/// in `ui/shell/shell.cpp`, which read `grid_pad_claim()`) and any grid-pad test through a `Shell`. This file only
/// opens a real `MenuScene` on a real root (`MenuScene::open` writes `ctx_` and resets `st_` without needing a `Shell`
/// at all, in `ui/scenes/menu/menu_scene.cpp`) and reads the new virtual straight off it.

#include "ports/menu_view_of.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/nodes/note.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/registry.h"

#include "ui/scenes/context_menu/context_menu_scene.h"

#include "support/song_fixture.h"

#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.scene;

using namespace deluge::ui::scenes;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::shell::GridPadClaim;
namespace nodes = deluge::ui::scenes::menu::nodes;

namespace {

/// @brief The context `SoundEditor::setup` resolves for a synth instrument clip: no kit, no
///        performance view, no session/arranger root -- `context_for`'s branch that lands on
///        `MenuContext::Root::Sound` (`menu::context_for`).
MenuContext sound_context(spec::SongFixture& fx) {
	return spec::ctx_of(*fx.song, deluge::gui::menuViewOf(fx.clip), 0, false, false, false,
	                    /*kit_global_fx=*/false);
}

} // namespace

// clang-format off
describe menu_grid_claim("MenuScene::grid_pad_claim -- SoundEditor::padAction's gate at "
                         "`origin/main:src/deluge/gui/ui/sound_editor.cpp`, declared", $ {
	it("answers ShortcutsOnly on a sound root", _ {
		// `padAction`'s three predicates are all false on a sound root, so the
		// `potentialShortcutPadAction` runs and claims -- the shortcut-only half of the port.
		spec::SongFixture fx = spec::make_synth_song();
		auto& scene = menu_scene();
		MenuContext ctx = sound_context(fx);
		scene.open(nodes::sound_root, ctx);
		expect(scene.grid_pad_claim()).to_equal(GridPadClaim::ShortcutsOnly);
	});

	it("answers None on a settings root", _ {
		// `SoundEditor::inSettingsMenu()` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) is one of `padAction`'s
		// three predicates, so legacy skips the shortcut arm entirely here and every pad falls through.
		spec::SongFixture fx = spec::make_synth_song();
		auto& scene = menu_scene();
		MenuContext ctx = sound_context(fx);
		ctx.root = MenuContext::Root::Settings;
		scene.open(nodes::root_settings, ctx);
		expect(scene.grid_pad_claim()).to_equal(GridPadClaim::None);
	});

	it("answers None on the note editor and the note-row editor roots", _ {
		// `padAction`'s other two predicates, `!inNoteEditor()` and `!inNoteRowEditor()`, are the
		// other half of the same gate `Root::Settings` above pins -- both roots skip the shortcut
		// arm exactly as the settings root does.
		spec::SongFixture fx = spec::make_synth_song();
		auto& scene = menu_scene();
		MenuContext ctx = sound_context(fx);

		ctx.root = MenuContext::Root::NoteEditor;
		scene.open(nodes::note_editor_root, ctx);
		expect(scene.grid_pad_claim()).to_equal(GridPadClaim::None);

		ctx.root = MenuContext::Root::NoteRowEditor;
		scene.open(nodes::note_row_editor_root, ctx);
		expect(scene.grid_pad_claim()).to_equal(GridPadClaim::None);
	});

	it("answers All for a scene that does not override it", _ {
		// The default is the safe direction: a scene that forgets to answer forwards nothing,
		// rather than forwarding something it wanted.
		expect(deluge::ui::scenes::context_menu::context_menu_scene().grid_pad_claim()).to_equal(GridPadClaim::All);
	});
});
// clang-format on

DELUGE_SPEC(menu_grid_claim_spec, menu_grid_claim)
