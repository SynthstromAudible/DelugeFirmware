/// @file
/// @brief The automation view over an audio clip, on the ports' fakes: a linear recording grown past the screen's edge
///        moves the view along only while no pad or button is held over it, as `main`'s audio cursor asks for no UI
///        mode but auditioning (`origin/main:src/deluge/gui/views/automation_view.cpp`); and under a clip transition
///        the view takes no press, as `main`'s allowed modes leave the transition's out.

#include "support/automation_fakes.h"
#include "support/note_edit_fakes.h"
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

#include "fakes.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.profile;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.scene;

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
	/// @brief Push (@p on) or let go of gold knob @p which with @p held down and @p shift.
	/// @return Whether the view took it from the knobs.
	bool gold_push(uint8_t which, bool on, std::initializer_list<ButtonId> held, bool shift = false) {
		deluge::ui::shell::ButtonSet buttons;
		for (const ButtonId b : held) {
			buttons.set(b, true);
		}
		return scene
		    .handle(UiEvent{.kind = UiEvent::Kind::EncoderButton,
		                    .on = on,
		                    .button = which == 0 ? ButtonId::ModEnc0 : ButtonId::ModEnc1},
		            UiContext{buttons, {}, shift, false, 0, deluge::ui::shell::deluge_profile()})
		    .handled;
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

	it("copies a gold knob's automation over the shown window on LEARN's push off the param editor, SHIFT pasting", _ {
		RecordingAudioClip r;
		deluge::ui::scenes::spec::RecordingNoteClipboard clipboard;
		r.ports.note_clipboard = &clipboard;
		expect(r.gold_push(1, true, {ButtonId::Learn})).to_be_true();
		expect(r.gold_push(0, true, {ButtonId::Learn, ButtonId::Shift}, true)).to_be_true();
		// The release, and a push without LEARN, are the knobs'.
		expect(r.gold_push(0, false, {ButtonId::Learn})).to_be_false();
		expect(r.gold_push(1, true, {})).to_be_false();
		expect(clipboard.calls)
		    .to_equal(std::vector<std::string>{std::format("copy_automation {}[0,{}) knob 1", kClipId, 16 * kZoom),
		                                       std::format("paste_automation {}[0,{}) knob 0", kClipId, 16 * kZoom)});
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
