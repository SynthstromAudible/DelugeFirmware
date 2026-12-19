/// @file
/// @brief The save browser's arms the song-browser differential does not reach: the options' COLLECT MEDIA and CREATE
///        FOLDER, the delete reaching the card, and a save refused while another runs. On
///        `tests/fixtures/card-song-browsers.card`, through the app's own catalogue.

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "support/fake_song_ports.h"
#include "support/popup_capture.h"

#include "gui/l10n/strings.h"
#include "gui/ui/shell_host/lister.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/song_save.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/save/save_scene.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"

#include "base/notify/notice_queue.h"
#include "fakes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "definitions_cxx.hpp"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/song_save.h"
#include "ui/scenes/menu/context.h"
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace sv = deluge::ui::scenes::save;
using deluge::ui::scenes::spec::FakeSongSave;

/// @brief The save browser opened over fakes, as the host opens it.
struct Opened {
	/// A lister the next fixture binds in place of the host's, which lands at once: one that holds the opening listing
	/// out. Reset by each fixture.
	inline static deluge::ui::scenes::bind::Lister* held_lister = nullptr;
	FakeSongSave save;
	bind::test::RecordingCardActions cards;
	/// @param name The song's name; empty for a song never saved.
	explicit Opened(std::string name = "SONG001") {
		save.name = std::move(name);
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = held_lister != nullptr ? held_lister : &deluge::gui::shell_host::lister();
		ctx.ports.song_save = &save;
		ctx.ports.card_actions = &cards;
		sv::save_scene().open(ctx);
		(void)sv::save_scene().on_enter(deluge::ui::shell::SceneId{sv::kSaveSceneKind, 0});
		(void)sv::save_scene().after_render(); // the opening listing, run inline, lands
	}
	~Opened() { sv::save_scene().on_exit(); }
	Opened(const Opened&) = delete;
	Opened& operator=(const Opened&) = delete;
};

/// @brief Shift+SAVE delivered to @p scene directly, so the popup it asks for can be read off its result.
template <class SceneT>
deluge::ui::shell::Result shift_save(SceneT& scene) {
	const deluge::ui::shell::InputLowering lowering{deluge::ui::scenes::deluge_profile(), {}};
	const deluge::ui::shell::UiContext ctx{lowering.held(), lowering.held_pads(), true, false, 0, lowering.profile(),
	                                       &lowering};
	return scene.handle(deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Button,
	                                               .on = true,
	                                               .button = deluge::ui::shell::ButtonId::Save},
	                    ctx);
}

/// @brief A press (@p on) or release of @p button delivered to the save scene directly, at @p now_ms.
deluge::ui::shell::Result press(deluge::ui::shell::ButtonId button, bool on, uint32_t now_ms = 0) {
	const deluge::ui::shell::InputLowering lowering{deluge::ui::scenes::deluge_profile(), {}};
	const deluge::ui::shell::UiContext ctx{lowering.held(), lowering.held_pads(), false,    false,
	                                       now_ms,          lowering.profile(),   &lowering};
	return sv::save_scene().handle(
	    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Button, .on = on, .button = button}, ctx);
}

/// @return Whether @p r closes the save browser.
bool closes(const deluge::ui::shell::Result& r) {
	for (const deluge::ui::shell::Action& a : r.actions) {
		if (a.kind == deluge::ui::shell::Action::Kind::Remove || a.kind == deluge::ui::shell::Action::Kind::Pop) {
			return true;
		}
	}
	return false;
}

/// @return How @p b is lit in the save scene's LED frame: "blink", "on", "off", or "" when the scene leaves it.
std::string led_of(deluge::ui::shell::ButtonId b) {
	deluge::ui::widgets::core::LedFrame frame;
	sv::save_scene().leds(frame);
	for (const auto& [id, led] : frame.entries()) {
		if (id == static_cast<deluge::ui::widgets::core::LedId>(b)) {
			using Kind = deluge::ui::widgets::core::LedState::Kind;
			return led.kind == Kind::On ? "on" : (led.kind == Kind::Off ? "off" : "blink");
		}
	}
	return "";
}

/// @return The popup string @p r asks the shell to show, or -1.
int popup_of(const deluge::ui::shell::Result& r) {
	for (const deluge::ui::shell::Action& a : r.actions) {
		if (a.kind == deluge::ui::shell::Action::Kind::Popup) {
			return a.popup_string;
		}
	}
	return -1;
}

} // namespace

// clang-format off
describe save_scene("the save browser", $ {
	it("shows the screen beneath until its folder lands, then appears whole", _ {
		deluge::ui::scenes::bind::test::FakeLister held;
		Opened::held_lister = &held;
		Opened o;
		Opened::held_lister = nullptr;
		expect(sv::save_scene().oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_true();
		expect(sv::save_scene().greyout_mask().cols).to_equal(uint32_t{0});
		held.land("SONGS", {{"SONG000.XML", false}});
		(void)sv::save_scene().after_render();
		expect(sv::save_scene().oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_false();
	});

	it("defers input while its folder lists, and takes it once the folder lands", _ {
		deluge::ui::scenes::bind::test::FakeLister held;
		Opened::held_lister = &held;
		Opened o;
		Opened::held_lister = nullptr;
		expect(sv::save_scene().defers_input()).to_be_true();
		held.land("SONGS", {{"SONG000.XML", false}});
		(void)sv::save_scene().after_render();
		expect(sv::save_scene().defers_input()).to_be_false();
	});

	it("offers the song's next free name, and saves it collecting media from the options", _ {
		Opened o;
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"SONG001A"});
		std::array<uint8_t, 3> options{};
		expect(sv::save_scene().options_now(options)).to_equal(std::size_t{2}); // COLLECT MEDIA, CREATE FOLDER
		expect(static_cast<int>(options[0])).to_equal(static_cast<int>(sv::SaveOption::CollectMedia));
		expect(sv::save_scene().option_chosen(sv::SaveOption::CollectMedia)).to_be_false();
		expect(o.save.requests.size()).to_equal(std::size_t{1});
		const bind::SaveRequest& r = o.save.requests[0];
		expect(r.dir).to_equal(std::string{"SONGS"});
		expect(r.name).to_equal(std::string{"SONG001A"});
		expect(r.may_overwrite).to_be_false();
		expect(r.collect_media).to_be_true();
		expect(static_cast<int>(sv::save_scene().state())).to_equal(static_cast<int>(sv::SaveScene::State::Saving));
	});

	it("offers a song never saved the slot after the folder's highest, its digits kept", _ {
		Opened o{""};
		// SONG001 and SONG002 are the folder's slots; MY_SONG is not one.
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"SONG003"});
		expect(sv::save_scene().file_index()).to_equal(-1);
	});

	it("offers a song never saved SONG1 in a folder with no song in it", _ {
		deluge::ui::scenes::bind::test::FakeLister lister;
		Opened::held_lister = &lister;
		Opened o{""};
		Opened::held_lister = nullptr;
		lister.land("SONGS", {});
		(void)sv::save_scene().after_render();
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"SONG1"});
	});

	it("passes over a SONG name with no digits when it finds the folder's highest slot", _ {
		deluge::ui::scenes::bind::test::FakeLister lister;
		Opened::held_lister = &lister;
		Opened o{""};
		Opened::held_lister = nullptr;
		lister.land("SONGS", {{"SONG001.XML", false}, {"SONG002.XML", false}, {"SONGZZZ.XML", false}});
		(void)sv::save_scene().after_render();
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"SONG003"});
	});

	it("asks the card for a folder of the typed name, waits for it, and goes into it once made", _ {
		deluge::ui::scenes::bind::test::FakeLister lister;
		Opened::held_lister = &lister;
		Opened o;
		Opened::held_lister = nullptr;
		lister.land("SONGS", {{"SONG001.XML", false}, {"SONG002.XML", false}});
		(void)sv::save_scene().after_render();
		o.save.folder_polls = 1;
		const std::string name{sv::save_scene().entered_text()};
		deluge::base::notify::Notice stale;
		while (deluge::base::notify::notices().pop(stale)) {}
		expect(sv::save_scene().option_chosen(sv::SaveOption::CreateFolder)).to_be_true();
		bool working = false;
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {
			working = working || n.kind == deluge::base::notify::Notice::Kind::Working;
		}
		expect(working).to_be_true();
		expect(o.save.folders_made.size()).to_equal(std::size_t{1});
		expect(o.save.folders_made[0]).to_equal("SONGS/" + name);
		// Still being made: input waits, and nothing is listed yet.
		const std::size_t listed = lister.requested.size();
		expect(sv::save_scene().defers_input()).to_be_true();
		(void)sv::save_scene().after_render();
		expect(sv::save_scene().defers_input()).to_be_true();
		expect(lister.requested.size()).to_equal(listed);
		(void)sv::save_scene().after_render(); // made: into it
		expect(lister.requested.size()).to_equal(listed + 1);
		expect(static_cast<int>(lister.requested.back().step))
		    .to_equal(static_cast<int>(deluge::ui::scenes::bind::ListingStep::INTO_FOLDER));
		expect(lister.requested.back().path).to_equal(name);
	});

	it("refuses a name the folder already holds with the card error, making nothing", _ {
		deluge::ui::scenes::bind::test::FakeLister lister;
		Opened::held_lister = &lister;
		Opened o;
		Opened::held_lister = nullptr;
		// A folder named as the typed name, in another case: the card compares names caselessly.
		lister.land("SONGS", {{"SONG001.XML", false}, {"song001a", true}});
		(void)sv::save_scene().after_render();
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"SONG001A"});
		deluge::base::notify::Notice stale;
		while (deluge::base::notify::notices().pop(stale)) {}
		expect(sv::save_scene().option_chosen(sv::SaveOption::CreateFolder)).to_be_true();
		int16_t error = 0;
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {
			if (n.kind == deluge::base::notify::Notice::Kind::Error) {
				error = n.error_code;
			}
		}
		expect(error).to_equal(static_cast<int16_t>(Error::SD_CARD));
		expect(o.save.folders_made.empty()).to_be_true();
		expect(sv::save_scene().defers_input()).to_be_false();
		expect(std::string{sv::save_scene().current_dir()}).to_equal(std::string{"SONGS"});
	});

	it("shows the card's error and stays where it is when the folder cannot be made", _ {
		Opened o;
		o.save.folder_error = 9;
		expect(sv::save_scene().option_chosen(sv::SaveOption::CreateFolder)).to_be_true();
		deluge::base::notify::Notice stale;
		while (deluge::base::notify::notices().pop(stale)) {}
		(void)sv::save_scene().after_render();
		expect(sv::save_scene().defers_input()).to_be_false();
		expect(std::string{sv::save_scene().current_dir()}).to_equal(std::string{"SONGS"});
		bool shown = false;
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {
			shown = shown || (n.kind == deluge::base::notify::Notice::Kind::Error && n.error_code == 9);
		}
		expect(shown).to_be_true();
	});

	it("asks the card to delete the selected file, and offers DELETE only on a file", _ {
		Opened o;
		// The opening lands on no entry: the offered name is a new file. Nothing to delete.
		expect(sv::save_scene().file_index()).to_equal(-1);
		sv::save_scene().delete_selected();
		expect(o.cards.removed.empty()).to_be_true();
		// A turn selects an entry; turning on past the folder lands on a file.
		const deluge::ui::shell::InputLowering lowering{deluge::ui::scenes::deluge_profile(), {}};
		const deluge::ui::shell::UiContext ctx{lowering.held(), lowering.held_pads(), lowering.shift(),
		                                       lowering.sticky(), 0,                   lowering.profile(),
		                                       &lowering};
		const auto turn = [&] {
			(void)sv::save_scene().handle(
			    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
			                               .encoder = deluge::ui::widgets::core::EncoderRole::Select,
			                               .delta = 1},
			    ctx);
		};
		turn();
		if (sv::save_scene().entered_text() == "LIVE") {
			turn();
		}
		std::array<uint8_t, 3> options{};
		const std::size_t n = sv::save_scene().options_now(options);
		expect(static_cast<int>(options[n - 1])).to_equal(static_cast<int>(sv::SaveOption::Delete));
		sv::save_scene().delete_selected();
		expect(o.cards.removed.size()).to_equal(std::size_t{1});
		expect(o.cards.removed[0].starts_with("SONGS/")).to_be_true();
	});

	it("refuses Shift+SAVE on a folder with a popup, and offers nothing for deletion", _ {
		Opened o;
		const deluge::ui::shell::InputLowering lowering{deluge::ui::scenes::deluge_profile(), {}};
		const deluge::ui::shell::UiContext ctx{lowering.held(), lowering.held_pads(), lowering.shift(),
		                                       lowering.sticky(), 0,                   lowering.profile(),
		                                       &lowering};
		for (int i = 0; i < 5 && sv::save_scene().entered_text() != "LIVE"; ++i) {
			(void)sv::save_scene().handle(
			    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
			                               .encoder = deluge::ui::widgets::core::EncoderRole::Select,
			                               .delta = 1},
			    ctx);
		}
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"LIVE"});
		const deluge::ui::shell::Result r = shift_save(sv::save_scene());
		expect(popup_of(r)).to_equal(static_cast<int>(deluge::l10n::String::STRING_FOR_FOLDERS_CANNOT_BE_DELETED_ON_THE_DELUGE));
		expect(o.cards.removed.empty()).to_be_true();
	});

	it("offers a song whose file is not in its folder the next free slot, as one never saved", _ {
		Opened o{"ROCK"};
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"SONG003"});
		expect(sv::save_scene().file_index()).to_equal(-1);
	});

	it("closes the options at once when COLLECT MEDIA's save is refused", _ {
		Opened o;
		o.save.overdubs = true; // the port shows OVERDUBS PENDING and refuses
		expect(sv::save_scene().option_chosen(sv::SaveOption::CollectMedia)).to_be_true();
		expect(o.save.requests.empty()).to_be_true();
		expect(static_cast<int>(sv::save_scene().state())).to_equal(static_cast<int>(sv::SaveScene::State::Browsing));
	});

	it("opens a preset row on the preset's own name with no entry selected, and offers no COLLECT MEDIA", _ {
		deluge::ui::scenes::spec::FakePresetSave preset;
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = &deluge::gui::shell_host::lister();
		ctx.ports.preset_save = &preset;
		sv::save_scene().open(ctx);
		expect(sv::save_scene().on_enter(
		           deluge::ui::shell::SceneId{sv::kSaveSceneKind, std::to_underlying(sv::SaveTarget::Synth)}))
		    .to_be_true();
		(void)sv::save_scene().after_render();
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"BASS"});
		expect(sv::save_scene().file_index()).to_equal(-1);
		std::array<uint8_t, 3> options{};
		expect(sv::save_scene().options_now(options)).to_equal(std::size_t{1});
		expect(static_cast<int>(options[0])).to_equal(static_cast<int>(sv::SaveOption::CreateFolder));
		sv::save_scene().on_exit();
	});

	it("opens a pattern row on a new PATTERN slot in its folder, blinking SAVE and BACK and no type, LOAD saving", _ {
		deluge::ui::scenes::spec::FakePresetSave pattern;
		pattern.name.clear();
		pattern.dir.clear();
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = &deluge::gui::shell_host::lister();
		ctx.ports.preset_save = &pattern;
		sv::save_scene().open(ctx);
		expect(sv::save_scene().on_enter(
		           deluge::ui::shell::SceneId{sv::kSaveSceneKind, std::to_underlying(sv::SaveTarget::DrumPattern)}))
		    .to_be_true();
		(void)sv::save_scene().after_render();
		expect(std::string{sv::descriptor(sv::SaveTarget::DrumPattern).title}).to_equal(std::string{"Save Drum Pattern"});
		expect(std::string{sv::save_scene().current_dir()}).to_equal(std::string{"PATTERNS/RHYTHMIC/DRUM"});
		expect(std::string{sv::save_scene().entered_text()}.starts_with("PATTERN")).to_be_true();
		expect(led_of(deluge::ui::shell::ButtonId::Save)).to_equal(std::string{"blink"});
		expect(led_of(deluge::ui::shell::ButtonId::Kit)).to_equal(std::string{""});
		(void)press(deluge::ui::shell::ButtonId::Load, true);
		(void)press(deluge::ui::shell::ButtonId::Load, false);
		expect(pattern.requests.size()).to_equal(std::size_t{1});
		expect(pattern.requests[0].dir).to_equal(std::string{"PATTERNS/RHYTHMIC/DRUM"});
		sv::save_scene().on_exit();
	});

	it("opens the MIDI device row on the linked file's name in its folder, and closes on BACK there", _ {
		deluge::ui::scenes::spec::FakePresetSave device;
		device.name = "DEV001";
		device.dir = "MIDI_DEVICES/DEFINITION";
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = &deluge::gui::shell_host::lister();
		ctx.ports.preset_save = &device;
		sv::save_scene().open(ctx);
		expect(sv::save_scene().on_enter(
		           deluge::ui::shell::SceneId{sv::kSaveSceneKind, std::to_underlying(sv::SaveTarget::MidiDevice)}))
		    .to_be_true();
		(void)sv::save_scene().after_render();
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"DEV001"});
		expect(sv::save_scene().file_index()).to_equal(-1);
		expect(closes(press(deluge::ui::shell::ButtonId::Back, true))).to_be_true();
		sv::save_scene().on_exit();
	});

	it("does not open a preset row without a preset saver", _ {
		FakeSongSave song;
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = &deluge::gui::shell_host::lister();
		ctx.ports.song_save = &song;
		sv::save_scene().open(ctx);
		expect(sv::save_scene().on_enter(
		           deluge::ui::shell::SceneId{sv::kSaveSceneKind, std::to_underlying(sv::SaveTarget::Kit)}))
		    .to_be_false();
		expect(sv::save_scene().is_open()).to_be_false();
	});

	it("starts no second save while one runs", _ {
		Opened o;
		expect(sv::save_scene().option_chosen(sv::SaveOption::CollectMedia)).to_be_false();
		// Refused: the OVERWRITE menu closes rather than waiting on a save that never started.
		expect(sv::save_scene().overwrite_confirmed()).to_be_false();
		expect(o.save.requests.size()).to_equal(std::size_t{1});
	});

	it("says a save refused while overdubs are pending, and starts nothing", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		Opened o;
		o.save.overdubs = true;
		expect(sv::save_scene().option_chosen(sv::SaveOption::CollectMedia)).to_be_true("the options close");
		expect(o.save.requests.size()).to_equal(std::size_t{0});
		expect(popups.last_popup())
		    .to_equal(std::string{deluge::l10n::get(deluge::l10n::String::STRING_FOR_OVERDUBS_PENDING)});
		deluge::base::notify::Notice said;
		while (deluge::base::notify::notices().pop(said)) {}
	});
});
// clang-format on

DELUGE_SPEC(save_scene_spec, save_scene)
