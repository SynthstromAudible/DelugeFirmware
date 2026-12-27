/// @file
/// @brief The tempo encoder goes to the current UI (`UI::tempoEncoderAction`), which hands what it does not take
///        itself to the tempo through the shell: the clip view and the automation view's note editor quantize over held
///        auditions with the feature on; every other UI, and those with nothing to quantize, change the tempo.

#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "hid/display/oled_canvas/canvas.h"
#include "hid/encoder_input.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/view.h"
#include "storage/load/song_loader.h"
#include "support/root_view_is.h"

#include "support/note_edit_rig.h"
#include "support/scene_steps.h"

#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ne = deluge::ui::test::note_edit;
namespace diff = deluge::ui::test::differential;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using diff::Step;

namespace {

constexpr uint8_t kAudition = 17;
constexpr uint8_t kShortcutX = 15;
constexpr uint8_t kShortcutY = 1;

/// @brief The quantize feature set for one example, restored after it.
struct QuantizeFeature {
	uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize);
	explicit QuantizeFeature(bool on) {
		runtimeFeatureSettings.set(
		    RuntimeFeatureSettingType::Quantize,
		    static_cast<uint32_t>(on ? RuntimeFeatureStateToggle::On : RuntimeFeatureStateToggle::Off));
	}
	~QuantizeFeature() { runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize, saved); }
	QuantizeFeature(const QuantizeFeature&) = delete;
	QuantizeFeature& operator=(const QuantizeFeature&) = delete;
};

/// @brief A UI that answers the tempo encoder as it is told and counts the turns it is handed.
class AnsweringUI final : public UI {
public:
	explicit AnsweringUI(ActionResult answer) : answer_(answer) {}
	ActionResult tempoEncoderAction(int8_t /*offset*/, bool /*encoderButtonPressed*/,
	                                bool /*shiftButtonPressed*/) override {
		++turns;
		return answer_;
	}
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) override {}
	UIType getUIType() override { return UIType::NONE; }
	int32_t turns = 0;

private:
	ActionResult answer_;
};

/// @brief The song's tempo, in its timer tick. Outside the session view a first turn shows the tempo and a second
///        changes it, so the examples that expect a change turn twice.
[[nodiscard]] uint32_t tempo() {
	return currentSong->getTimePerTimerTickRounded();
}

} // namespace

// clang-format off
describe tempo_encoder_routing("hid the tempo encoder's routing through the current UI", $ {
	it("asks the current UI for every turn, and leaves the tempo to the UI", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		AnsweringUI dealing{ActionResult::DEALT_WITH};
		const uint32_t before = tempo();
		deluge::hid::encoders::tempoTurned(dealing, 1, false, false);
		deluge::hid::encoders::tempoTurned(dealing, 1, false, false);
		expect(dealing.turns).to_equal(2);
		expect(tempo()).to_equal(before, "dealt with: the tempo stays");

		AnsweringUI passing{ActionResult::NOT_DEALT_WITH};
		deluge::hid::encoders::tempoTurned(passing, 1, false, false);
		deluge::hid::encoders::tempoTurned(passing, 1, false, false);
		expect(passing.turns).to_equal(2);
		expect(tempo()).to_equal(before, "not dealt with: no tempo of its own to turn");
	});

	it("changes the tempo with every UI taken down by a load while the song plays, its swap armed", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::optional<deluge::ports::view::RootKind> root = deluge::ui::scenes::spec::app_root_kind();
		playbackHandler.playButtonPressed(kInternalButtonPressLatency);
		deluge::storage::load::songLoader.set_arm_state(deluge::base::notify::ArmState::Armed);
		nullifyUIs();
		const uint32_t before = tempo();
		deluge::hid::encoders::tempoTurned(*getCurrentUI(), 1, false, false);
		deluge::hid::encoders::tempoTurned(*getCurrentUI(), 1, false, false);
		const uint32_t after = tempo();
		deluge::storage::load::songLoader.clear_arm_state();
		playbackHandler.endPlayback();
		if (root) {
			seat_root(*root);
		}
		expect(after).not_().to_equal(before);
	});

	it("quantizes in the clip view over a held audition with the feature on, the tempo unchanged", _ {
		const QuantizeFeature feature{true};
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, 3, true)});
		const uint32_t before = tempo();
		run.feed({Step::turn(EncoderRole::Tempo, 1)});
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Quantizing)).to_equal(true, "the quantize run open");
		expect(tempo()).to_equal(before);
		run.feed({Step::pad(kAudition, 3, false)});
	});

	it("changes the tempo in the clip view with the feature off, an audition held", _ {
		const QuantizeFeature feature{false};
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, 3, true)});
		const uint32_t before = tempo();
		run.feed({Step::turn(EncoderRole::Tempo, 1), Step::turn(EncoderRole::Tempo, 1)});
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Quantizing)).to_equal(false);
		expect(tempo()).not_().to_equal(before);
		run.feed({Step::pad(kAudition, 3, false)});
	});

	it("changes the tempo in the clip view with the feature on and nothing held", _ {
		const QuantizeFeature feature{true};
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const uint32_t before = tempo();
		run.feed({Step::turn(EncoderRole::Tempo, 1), Step::turn(EncoderRole::Tempo, 1)});
		expect(tempo()).not_().to_equal(before);
	});

	it("changes the tempo in the session view with the feature on", _ {
		const QuantizeFeature feature{true};
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.rig.start = ne::Start::SESSION_ROWS;
		run.begin();
		const uint32_t before = tempo();
		run.feed({Step::turn(EncoderRole::Tempo, 1), Step::turn(EncoderRole::Tempo, 1)});
		expect(tempo()).not_().to_equal(before);
	});

	it("changes the tempo in the automation view's param editor with the feature on", _ {
		const QuantizeFeature feature{true};
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin();
		expect(automation_in_note_editor()).to_equal(false);
		const uint32_t before = tempo();
		run.feed({Step::turn(EncoderRole::Tempo, 1), Step::turn(EncoderRole::Tempo, 1)});
		expect(tempo()).not_().to_equal(before);
	});

	it("quantizes in the automation view's note editor over a held audition with the feature on", _ {
		const QuantizeFeature feature{true};
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, 3, true), Step::pad(kShortcutX, kShortcutY, true),
		           Step::pad(kShortcutX, kShortcutY, false)});
		expect(automation_in_note_editor()).to_equal(true, "the note editor open");
		const uint32_t before = tempo();
		run.feed({Step::turn(EncoderRole::Tempo, 1)});
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Quantizing)).to_equal(true, "the quantize run open");
		expect(tempo()).to_equal(before);
		run.feed({Step::pad(kAudition, 3, false)});
	});
});
// clang-format on

DELUGE_SPEC(tempo_encoder_routing_spec, tempo_encoder_routing)
