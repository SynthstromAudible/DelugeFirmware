// clang-format off
#include "ui/scenes/services/song_readouts.h"
#include "ui/shell/scene.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::ui::scenes::services::KeyShown;
using deluge::ui::scenes::services::ReadoutHost;
using deluge::ui::scenes::services::ReadoutPlace;
using deluge::ui::shell::SongReadout;

namespace {

/// A scene whose screen draws the tempo and the key as asked.
class ReadoutScene final : public deluge::ui::shell::Scene {
public:
	deluge::ui::shell::SceneKind kind() const override { return deluge::ui::shell::SceneKind::FirstApp; }
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent&, const deluge::ui::shell::UiContext&) override {
		return deluge::ui::shell::Result::unhandled();
	}
	bool draws_song_readout(SongReadout what) const override {
		return what == SongReadout::Tempo ? tempo : key;
	}
	bool tempo = false;
	bool key = false;
};

constexpr ReadoutHost kOnRoot{.root_current = true, .permanent_popup = false};

} // namespace

describe song_readouts("services::place_of and KeyShown", $ {
	it("draws a readout on the screen of a scene that draws it, and in a popup over one that does not", _ {
		ReadoutScene scene;
		expect(deluge::ui::scenes::services::place_of(scene, SongReadout::Tempo, kOnRoot)).to_equal(ReadoutPlace::Popup);
		scene.tempo = true;
		expect(deluge::ui::scenes::services::place_of(scene, SongReadout::Tempo, kOnRoot)).to_equal(ReadoutPlace::Screen);
		// The key is its own readout: a scene that draws the tempo alone leaves the key to a popup.
		expect(deluge::ui::scenes::services::place_of(scene, SongReadout::KeyAndScale, kOnRoot)).to_equal(ReadoutPlace::Popup);
		scene.key = true;
		scene.tempo = false;
		expect(deluge::ui::scenes::services::place_of(scene, SongReadout::KeyAndScale, kOnRoot)).to_equal(ReadoutPlace::Screen);
		expect(deluge::ui::scenes::services::place_of(scene, SongReadout::Tempo, kOnRoot)).to_equal(ReadoutPlace::Popup);
	});

	it("pops up a readout while a UI is open over the root view or a permanent popup is up", _ {
		ReadoutScene scene;
		scene.tempo = true;
		scene.key = true;
		const ReadoutHost over_root{.root_current = false, .permanent_popup = false};
		const ReadoutHost permanent{.root_current = true, .permanent_popup = true};
		expect(deluge::ui::scenes::services::place_of(scene, SongReadout::Tempo, over_root)).to_equal(ReadoutPlace::Popup);
		expect(deluge::ui::scenes::services::place_of(scene, SongReadout::KeyAndScale, over_root)).to_equal(ReadoutPlace::Popup);
		expect(deluge::ui::scenes::services::place_of(scene, SongReadout::Tempo, permanent)).to_equal(ReadoutPlace::Popup);
		expect(deluge::ui::scenes::services::place_of(scene, SongReadout::KeyAndScale, permanent)).to_equal(ReadoutPlace::Popup);
	});

	it("words the tempo popup", _ {
		expect(deluge::ui::scenes::services::tempo_popup_text("120")).to_equal(std::string{"Tempo: 120"});
		expect(deluge::ui::scenes::services::tempo_popup_text("FAST")).to_equal(std::string{"Tempo: FAST"});
	});

	it("takes each root note once until another one is shown, and starts from 0", _ {
		KeyShown shown;
		expect(static_cast<int32_t>(shown.take(0))).to_equal(0);
		expect(static_cast<int32_t>(shown.take(5))).to_equal(1);
		expect(static_cast<int32_t>(shown.take(5))).to_equal(0);
		expect(static_cast<int32_t>(shown.take(7))).to_equal(1);
		expect(static_cast<int32_t>(shown.take(5))).to_equal(1);
		shown.forget();
		expect(static_cast<int32_t>(shown.take(0))).to_equal(0);
	});
});

DELUGE_SPEC(song_readouts_spec, song_readouts)
