/// @file
/// @brief What the song context menus do to the song through the board: CLEAR SONG, the two stem export menus, MIDI
///        LEARN and SONG MACROS (which hold a song view mode), and how a stray pad ends a menu that has no pad hook.
///        The song's actions are a recorder's, so no song is touched.

#include "support/browser_behaviour.h"

#include "ui/scenes/bind/ports/song_actions.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace cm = deluge::ui::scenes::context_menu;
using cm::DescriptorId;
using deluge::ui::scenes::spec::BoardDriver;
using deluge::ui::shell::ButtonId;

/// @brief A song-actions port that counts what it is asked.
struct CountingSongActions final : bind::SongActions {
	int cleared = 0, stem_cancels = 0, learn_exits = 0, macro_exits = 0;
	void clear_song() override { ++cleared; }
	void cancel_stem_export() override { ++stem_cancels; }
	void start_stem_export() override {}
	void start_drum_stem_export() override {}
	void start_clip_stem_export() override {}
	[[nodiscard]] std::expected<void, bind::Refusal> enter_midi_learn() override { return {}; }
	void exit_midi_learn() override { ++learn_exits; }
	void enter_macros_config() override {}
	void exit_macros_config() override { ++macro_exits; }
	[[nodiscard]] std::optional<std::string_view> selected_macro_kind() const override { return std::nullopt; }
	void select_scale(deluge::music::ScaleChoice /*scale*/) override {}
};

/// The sidebar's audition column: the one pad column a session-mode menu takes.
constexpr int32_t kAuditionColumn = 17;

/// @brief One context menu open on its own, over a song-actions recorder.
struct MenuRig : BoardDriver {
	CountingSongActions song;
	explicit MenuRig(DescriptorId id) {
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.song_actions = &song;
		cm::context_menu_scene().open(ctx);
		shell.init(deluge::ui::shell::SceneId{cm::kContextMenuSceneKind, static_cast<uint16_t>(id)});
		run(100);
		drain_notices();
	}
	~MenuRig() { unwind(); }
	bool up() { return shell.stack().depth() > 0 && top_kind() == cm::kContextMenuSceneKind; }
};

} // namespace

// clang-format off
describe context_menu_behaviour("the song context menus, through the board", $ {
	it("replaces the song once on OK, and stays up for the replacement to take it down", _ {
		MenuRig r{DescriptorId::ClearSong};
		r.press(ButtonId::SelectEnc);
		expect(r.song.cleared).to_equal(1);
		expect(r.up()).to_be_true();
	});

	it("clears nothing when BACK leaves CLEAR SONG", _ {
		MenuRig r{DescriptorId::ClearSong};
		r.press(ButtonId::Back);
		expect(r.song.cleared).to_equal(0);
		expect(r.up()).to_be_false();
	});

	it("stops the stem export on OK and closes", _ {
		MenuRig r{DescriptorId::CancelStemExport};
		r.press(ButtonId::SelectEnc);
		expect(r.song.stem_cancels).to_equal(1);
		expect(r.up()).to_be_false();
	});

	it("keeps the stem export running when BACK leaves STOP EXPORT", _ {
		MenuRig r{DescriptorId::CancelStemExport};
		r.press(ButtonId::Back);
		expect(r.song.stem_cancels).to_equal(0);
		expect(r.up()).to_be_false();
	});

	it("only closes on OK once the export is done, asking nothing of the song", _ {
		MenuRig r{DescriptorId::DoneStemExport};
		r.press(ButtonId::SelectEnc);
		expect(r.up()).to_be_false();
		expect(r.song.stem_cancels).to_equal(0);
		expect(r.song.cleared).to_equal(0);
	});

	it("takes the song view out of MIDI learn on OK, and on BACK, closing either way", _ {
		MenuRig ok{DescriptorId::MidiLearnMode};
		ok.press(ButtonId::SelectEnc);
		expect(ok.song.learn_exits).to_equal(1);
		expect(ok.up()).to_be_false();
		MenuRig back{DescriptorId::MidiLearnMode};
		back.press(ButtonId::Back);
		expect(back.song.learn_exits).to_equal(1);
		expect(back.up()).to_be_false();
	});

	it("takes the song view out of the macro configuration on OK, and on BACK, closing either way", _ {
		MenuRig ok{DescriptorId::SongMacros};
		ok.press(ButtonId::SelectEnc);
		expect(ok.song.macro_exits).to_equal(1);
		expect(ok.song.learn_exits).to_equal(0);
		expect(ok.up()).to_be_false();
		MenuRig back{DescriptorId::SongMacros};
		back.press(ButtonId::Back);
		expect(back.song.macro_exits).to_equal(1);
		expect(back.up()).to_be_false();
	});

	it("leaves MIDI learn on a press of the audition column, and closes", _ {
		MenuRig r{DescriptorId::MidiLearnMode};
		r.pad(kAuditionColumn, 2, true);
		expect(r.song.learn_exits).to_equal(1);
		expect(r.up()).to_be_false();
	});

	it("leaves the macro configuration on a press of the audition column, and closes", _ {
		MenuRig r{DescriptorId::SongMacros};
		r.pad(kAuditionColumn, 5, true);
		expect(r.song.macro_exits).to_equal(1);
		expect(r.up()).to_be_false();
	});

	it("stays in MIDI learn when the audition column is released without a press, and for a main-grid pad", _ {
		MenuRig r{DescriptorId::MidiLearnMode};
		r.pad(kAuditionColumn, 2, false);
		r.pad(3, 3, true);
		expect(r.song.learn_exits).to_equal(0);
	});

	it("closes on any pad press of a menu with no pad hook, and swallows the release", _ {
		MenuRig r{DescriptorId::ClearSong};
		r.pad(5, 4, false);
		expect(r.up()).to_be_true();
		expect(r.song.cleared).to_equal(0);
		r.pad(5, 4, true);
		expect(r.up()).to_be_false();
		expect(r.song.cleared).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(context_menu_behaviour_spec, context_menu_behaviour)
