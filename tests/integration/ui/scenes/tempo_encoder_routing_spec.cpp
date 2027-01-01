/// @file
/// @brief The tempo encoder goes through the shell: the clip view and the automation view's note editor quantize over
///        held auditions with the feature on; every other view, those with nothing to quantize, and the load's window
///        with every scene taken down, change the tempo.

#include "app/hosts.h"
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/automation_view.h"
#include "ports/view.h"
#include "storage/load/song_loader.h"
#include "support/root_view_is.h"

#include "support/note_edit_rig.h"
#include "support/scene_steps.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.gesture;
import deluge.ui.shell.profile;

namespace ne = deluge::ui::test::note_edit;
namespace script = deluge::ui::test::scene_steps;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using script::Step;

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

/// @brief The song's tempo, in its timer tick. Outside the session view a first turn shows the tempo and a second
///        changes it, so the examples that expect a change turn twice.
[[nodiscard]] uint32_t tempo() {
	return currentSong->getTimePerTimerTickRounded();
}

} // namespace

// clang-format off
describe tempo_encoder_routing("the tempo encoder's routing through the shell", $ {
	it("changes the tempo with every scene taken down by a load while the song plays, its swap armed", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::optional<deluge::ports::view::RootKind> root = deluge::ui::scenes::spec::app_root_kind();
		playbackHandler.playButtonPressed(kInternalButtonPressLatency);
		deluge::storage::load::songLoader.set_arm_state(deluge::base::notify::ArmState::Armed);
		deluge::app::take_down_uis();
		expect(deluge::ports::view::between_songs()).to_be_true();
		const uint32_t before = tempo();
		run.feed({Step::turn(EncoderRole::Tempo, 1), Step::turn(EncoderRole::Tempo, 1)});
		const uint32_t after = tempo();
		deluge::storage::load::songLoader.clear_arm_state();
		playbackHandler.endPlayback();
		if (root) {
			deluge::app::seat_root(*root);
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
