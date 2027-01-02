/// @file
/// @brief The clip transition service's edges: what a transition refuses of the clip views' input
///        (`services::transition_refuses`) -- every press and turn while one plays, as legacy's transition modes
///        refused them, never a release, which ends what its press began -- and a transition asked of a shell that has
///        no grid to play it on, which ends at once rather than hold the UI.

#include "support/transitioning_session.h"

#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/services/clip_transition.h"

#include <cstdint>
#include <span>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.grid.frame;
import deluge.ui.shell.profile;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.shell;
import deluge.ui.shell.surfaces;

namespace bind = deluge::ui::scenes::bind;
namespace shell = deluge::ui::shell;
using deluge::ui::scenes::services::ClipTransition;
using deluge::ui::scenes::services::ClipTransitionSpec;
using deluge::ui::scenes::services::transition_refuses;
using deluge::ui::scenes::spec::TransitioningSession;
using deluge::ui::widgets::core::EncoderRole;
using shell::ButtonId;
using shell::UiEvent;

namespace {

/// @brief Surfaces never built, as a shell finds them before boot: no grid to play a tween on.
class UnbuiltSurfaces final : public shell::SurfaceSet {
public:
	bool oled_busy(uint8_t /*index*/) override { return false; }
	void blit(uint8_t /*index*/, std::span<const uint8_t> /*bytes*/, uint16_t /*w*/, uint16_t /*h*/) override {}
	uint32_t pad_output_space() override { return 0; }
	void send_columns(uint8_t /*pair_index*/, const shell::ColumnPair& /*pair*/) override {}
	void flash_pad(uint8_t /*x*/, uint8_t /*y*/, deluge::ui::widgets::grid::FlashColour /*colour*/) override {}
	void set_led(uint8_t /*board_led*/, bool /*on*/) override {}
	void set_indicator(uint8_t /*which*/, const deluge::ui::widgets::core::KnobIndicator& /*indicator*/) override {}
	void flush() override {}
};

int g_arrived = 0;
int g_landed = 0;

} // namespace

// clang-format off
describe clip_transition_service_group("services the clip transition's edges", $ {
	it("refuses presses and turns while a transition plays, and passes their releases", _ {
		TransitioningSession session;
		bind::Ports ports{};
		ports.session = &session;
		expect(transition_refuses(&ports, UiEvent{.kind = UiEvent::Kind::Pad, .velocity = 64, .on = true})).to_be_true();
		expect(transition_refuses(&ports, UiEvent{.kind = UiEvent::Kind::Pad, .on = false})).to_be_false();
		expect(transition_refuses(&ports, UiEvent{.kind = UiEvent::Kind::Button, .on = true, .button = ButtonId::Shift}))
		    .to_be_true();
		expect(transition_refuses(&ports, UiEvent{.kind = UiEvent::Kind::Button, .on = false, .button = ButtonId::Shift}))
		    .to_be_false();
		expect(transition_refuses(&ports, UiEvent{.kind = UiEvent::Kind::EncoderButton, .on = true})).to_be_true();
		expect(transition_refuses(&ports, UiEvent{.kind = UiEvent::Kind::EncoderButton, .on = false})).to_be_false();
		expect(transition_refuses(&ports,
		                          UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = EncoderRole::Horizontal, .delta = 1}))
		    .to_be_true();
	});

	it("refuses nothing with no transition playing, nor with no session facts", _ {
		TransitioningSession session;
		session.on = false;
		bind::Ports ports{};
		ports.session = &session;
		const UiEvent press{.kind = UiEvent::Kind::Pad, .velocity = 64, .on = true};
		expect(transition_refuses(&ports, press)).to_be_false();
		expect(transition_refuses(nullptr, press)).to_be_false();
		ports.session = nullptr;
		expect(transition_refuses(&ports, press)).to_be_false();
	});

	it("ends a transition at once, arriving and landing as the tick is delivered, on a shell with no grid", _ {
		UnbuiltSurfaces surfaces;
		const shell::SceneRegistry reg{};
		shell::Shell sh{surfaces, deluge::ui::scenes::deluge_profile(), reg, shell::Services{}, shell::ShellConfig{}};
		g_arrived = 0;
		g_landed = 0;
		ClipTransition player;
		player.start(sh, ClipTransitionSpec{}, 0,
		             {.arrived = [] { ++g_arrived; }, .landed = [] { ++g_landed; }, .held = nullptr});
		player.deliver();
		expect(g_arrived).to_equal(1);
		expect(g_landed).to_equal(1);
		expect(player.running()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(clip_transition_service_spec, clip_transition_service_group)
