/// @file
/// @brief The automation view over an audio clip, on the ports' fakes: a linear recording grown past the screen's edge
///        moves the view along only while no pad or button is held over it, as `main`'s audio cursor asks for no UI
///        mode but auditioning (`origin/main:src/deluge/gui/views/automation_view.cpp`); and under a clip transition
///        the view takes no press, as `main`'s allowed modes leave the transition's out.

#include "support/automation_fakes.h"
#include "support/transitioning_session.h"

#include "project/clip_address.h"
#include "project/param_address.h"
#include "project/song.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/scene.h"

#include "fakes.h"

#include <cstddef>
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace project = deluge::project;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::scenes::automation::AutomationScene;
using deluge::ui::scenes::spec::FakeAutomationFacts;
using deluge::ui::scenes::spec::TransitioningSession;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;
using Write = bind::test::RecordingClipWrites::Call;

namespace {

constexpr uint32_t kClipId = 5;
constexpr uint32_t kZoom = 24;

/// @brief An audio clip recording linearly, its play position at the screen's right edge, the clock running and the
///        view current; the automation view open on it.
struct RecordingAudioClip {
	bind::test::FakeHost host;
	FakeAutomationFacts facts;
	deluge::ui::scenes::services::NoteEditSession session;
	bind::Ports ports = host.ports();
	project::Song model;
	AutomationScene scene;
	RecordingAudioClip() {
		facts.owner = {.owner = project::OwnerId::clip(kClipId), .source = bind::ParamSource::AudioClip};
		facts.limits = {.max_length = 64 * kZoom, .max_zoom = kZoom, .loop_length = 16 * kZoom};
		host.clips.audio_clips[kClipId] = bind::AudioClipFact{.unarmed = true};
		host.clips.playing_at[kClipId] = 16 * kZoom;
		host.clips.recording_linearly[kClipId] = true;
		host.clips.navigation = bind::ClipNavigation{.x_scroll = 0, .x_zoom = kZoom};
		host.transport.clocks = true;
		ports.automation = &facts;
		ports.note_session = &session;
		scene.set_ports(&ports);
		scene.open(project::ClipAddress{.clip_id = kClipId}, &model);
	}
	RecordingAudioClip(const RecordingAudioClip&) = delete;
	RecordingAudioClip& operator=(const RecordingAudioClip&) = delete;
	/// @brief The navigation writes the view has made.
	[[nodiscard]] size_t navigation_writes() const {
		size_t n = 0;
		for (const Write& call : host.clip_writes.calls) {
			n += call.kind == Write::Kind::NAVIGATION ? 1 : 0;
		}
		return n;
	}
	/// @brief Press (@p on) or release the horizontal encoder's button.
	void x_button(bool on) {
		(void)scene.handle(UiEvent{.kind = UiEvent::Kind::Button, .on = on, .button = ButtonId::XEnc},
		                   UiContext{{}, {}, false, false, 0, deluge::ui::shell::deluge_profile()});
	}
};

} // namespace

// clang-format off
describe automation_on_fakes_group("scenes/automation an audio clip's view on the ports' fakes", $ {
	it("follows a linear recording past the screen's edge only with no pad or button held", _ {
		RecordingAudioClip r;
		r.x_button(true);
		(void)r.scene.present_ticks();
		expect(r.navigation_writes()).to_equal(size_t{0});

		r.x_button(false);
		(void)r.scene.present_ticks();
		expect(r.navigation_writes()).to_equal(size_t{1});
	});

	it("takes no press while a clip transition plays", _ {
		RecordingAudioClip r;
		TransitioningSession transitioning;
		r.ports.session = &transitioning;
		r.x_button(true); // refused: no hold to keep the view still
		transitioning.on = false;
		(void)r.scene.present_ticks();
		expect(r.navigation_writes()).to_equal(size_t{1});
	});
});
// clang-format on

DELUGE_SPEC(automation_on_fakes_spec, automation_on_fakes_group)
