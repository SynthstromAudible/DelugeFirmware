/// @file
/// @brief What the scenes' shared services do to the song or the shell: which presses the launch grammar takes and what
///        each asks of the song, how the record-arming view opens and ends, which refusals and clears a notice is
///        raised for, and how a macro slot's facts read. Ports are recorders; no song is touched.

#include "project/clip_address.h"
#include "project/launch_style.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "support/popup_capture.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/bind/ports/session_macros.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/services/clip_launch.h"
#include "ui/scenes/services/clipboard_notices.h"
#include "ui/scenes/services/macro_cell.h"
#include "ui/scenes/services/record_arming.h"
#include "ui/scenes/services/track_notices.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ui/widgets/grid/columns.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace services = deluge::ui::scenes::services;
namespace grid = deluge::ui::widgets::grid;
using deluge::project::ClipAddress;
using deluge::project::TrackId;
using deluge::project::TrackKind;
using deluge::ui::scenes::services::ClipLaunch;
using deluge::ui::scenes::services::RecordArming;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::ButtonSet;
using deluge::ui::shell::UiContext;

/// @brief A launch port that writes each action down.
struct WrittenLaunch final : bind::LaunchActions {
	std::vector<std::string> calls;
	bool cycles = true;
	void toggle(ClipAddress c, bool) override { calls.push_back("toggle " + std::to_string(c.clip_id)); }
	void solo(ClipAddress c, bool) override { calls.push_back("solo " + std::to_string(c.clip_id)); }
	void toggle_record_arm(ClipAddress c) override { calls.push_back("record_arm " + std::to_string(c.clip_id)); }
	bool arming_view_press(ClipAddress c) override {
		calls.push_back("arming_view " + std::to_string(c.clip_id));
		return true;
	}
	void arm_section(uint8_t s) override { calls.push_back("arm_section " + std::to_string(s)); }
	void start_section(uint8_t s, bool) override { calls.push_back("start_section " + std::to_string(s)); }
	bool cycle_clip_section(ClipAddress c) override {
		calls.push_back("cycle " + std::to_string(c.clip_id));
		return cycles;
	}
	void set_section_repeats(uint8_t s, int32_t n) override {
		calls.push_back("repeats " + std::to_string(s) + " " + std::to_string(n));
	}
	void next_section_command(int8_t) override {}
	void cancel_arming() override {}
	void set_launch_style(ClipAddress, deluge::project::LaunchStyle) override {}
	void loop_command(bool) override {}
	void disarm(ClipAddress) override {}
	void switch_to_session() override {}
	void mute_in_arrangement(TrackId) override {}
	void solo_in_arrangement(TrackId) override {}
	void arm_track(TrackId) override {}
};

/// @brief A session that holds no clips and a section that repeats twice; nothing else is read.
struct EmptySession final : bind::SessionFacts {
	[[nodiscard]] std::vector<bind::SessionClipFact> clips() const override { return {}; }
	[[nodiscard]] std::vector<uint32_t> grid_tracks() const override { return {}; }
	[[nodiscard]] std::optional<bind::SessionClipFact> clip_at(uint32_t, uint8_t) const override { return {}; }
	[[nodiscard]] bind::SectionFact section(uint8_t) const override { return {.repeats = 2}; }
	[[nodiscard]] bind::RowImage row_image(ClipAddress) const override { return {}; }
	[[nodiscard]] bind::SessionScreen screen() const override { return {}; }
	[[nodiscard]] std::optional<int32_t> launch_countdown() const override { return {}; }
	[[nodiscard]] bool arrangement_playing() const override { return false; }
	[[nodiscard]] bool session_playing() const override { return false; }
	[[nodiscard]] bool any_soloing() const override { return false; }
	[[nodiscard]] int32_t rows_scroll() const override { return 0; }
	[[nodiscard]] bool grid_layout() const override { return false; }
	[[nodiscard]] bind::GridSettings grid_settings() const override { return {}; }
	[[nodiscard]] int32_t grid_scroll_x() const override { return 0; }
	[[nodiscard]] int32_t grid_scroll_y() const override { return 0; }
	[[nodiscard]] bind::SessionNavigation navigation() const override { return {}; }
	[[nodiscard]] bool transitioning() const override { return false; }
	[[nodiscard]] bind::RowPlay row_play(ClipAddress) const override { return {}; }
	[[nodiscard]] bool any_armed() const override { return false; }
	[[nodiscard]] bool arm_flash_on() const override { return false; }
	[[nodiscard]] std::optional<ClipAddress> current_clip() const override { return std::nullopt; }
	[[nodiscard]] bool frontmost() const override { return true; }
	[[nodiscard]] TrackKind new_clip_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
	[[nodiscard]] TrackKind new_track_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
};

struct LaunchRig {
	WrittenLaunch launch;
	EmptySession facts;
	bind::Ports ports{};
	ButtonSet held{};
	deluge::ui::widgets::core::PadMask pads{};
	ClipLaunch service;
	LaunchRig() {
		ports.launch = &launch;
		ports.session = &facts;
		service.set_ports(&ports);
	}
	[[nodiscard]] UiContext at(uint32_t now_ms, bool shift = false) const {
		return UiContext{held, pads, shift, false, now_ms, deluge::ui::scenes::deluge_profile()};
	}
	bool status(uint32_t clip, bool on, uint32_t t, ClipLaunch::Around around = {}) {
		return service.status_pad(ClipAddress{clip}, on, at(t), around);
	}
	bool section(uint8_t s, uint32_t clip, bool on, uint32_t t, bool shift = false, ClipLaunch::Around around = {}) {
		return service.section_pad(s, ClipAddress{clip}, on, at(t, shift), around);
	}
};

/// A change hook's record of what the arming view did.
std::vector<bool>& hook_log() {
	static std::vector<bool> log;
	return log;
}

} // namespace

// clang-format off
describe services_behaviour("the scenes' shared services", $ {
	context("the launch grammar", _ {
		it("sends a status press to the arming view alone while it is open", _ {
			LaunchRig r;
			r.service.arming().open(100);
			expect(r.status(4, true, 110)).to_be_true();
			expect(r.launch.calls).to_equal(std::vector<std::string>{"arming_view 4"});
			expect(r.service.status_held()).to_be_false();
		});

		it("takes a status release only when its press began a hold", _ {
			LaunchRig r;
			expect(r.status(4, false, 100)).to_be_false();
			(void)r.status(4, true, 110);
			expect(r.service.status_held()).to_be_true();
			expect(r.status(4, false, 160)).to_be_true();
			expect(r.service.status_held()).to_be_false();
		});

		it("begins no section hold while a status pad is held, and arms nothing on that section's release", _ {
			LaunchRig r;
			(void)r.status(4, true, 100);
			r.launch.calls.clear(); // the status press launched its clip; the section pad adds nothing
			expect(r.section(1, 4, true, 110)).to_be_false();
			expect(r.service.held_section().has_value()).to_be_false();
			(void)r.section(1, 4, false, 150);
			expect(r.launch.calls.size()).to_equal(std::size_t{0});
		});

		it("begins no section hold while the arming view is open", _ {
			LaunchRig r;
			r.service.arming().open(100);
			(void)r.section(1, 4, true, 110);
			expect(r.service.held_section().has_value()).to_be_false();
		});

		it("arms a tapped section on release, but nothing when SHIFT is held at the release", _ {
			LaunchRig r;
			(void)r.section(3, 4, true, 100);
			expect(r.service.held_section().has_value()).to_be_true();
			expect(r.section(3, 4, false, 150)).to_be_true();
			expect(r.launch.calls).to_equal(std::vector<std::string>{"arm_section 3"});
			r.launch.calls.clear();
			(void)r.section(3, 4, true, 200);
			(void)r.section(3, 4, false, 250, /*shift=*/true);
			expect(r.launch.calls.size()).to_equal(std::size_t{0});
			expect(r.service.held_section().has_value()).to_be_false();
		});

		it("leaves a section pad to the clip's own hold when a clip is held, arming that section on its release", _ {
			LaunchRig r;
			expect(r.section(2, 4, true, 100, false, {.clip_held = true})).to_be_false();
			expect(r.service.held_section().has_value()).to_be_false();
			expect(r.service.consumed_clip_release()).to_be_true();
			expect(r.section(2, 4, false, 150, false, {.clip_held = true})).to_be_false();
			expect(r.launch.calls).to_equal(std::vector<std::string>{"arm_section 2"});
		});

		it("does nothing for any pad while a port is missing or MIDI learn is on", _ {
			LaunchRig r;
			(void)r.status(4, true, 100, {.learning = true});
			(void)r.section(1, 4, true, 100, false, {.learning = true});
			expect(r.launch.calls.size()).to_equal(std::size_t{0});
			expect(r.service.status_held()).to_be_false();
			expect(r.service.held_section().has_value()).to_be_false();
			ClipLaunch bare;
			expect(bare.status_pad(ClipAddress{4}, true, r.at(100), {})).to_be_false();
			expect(bare.section_pad(1, ClipAddress{4}, true, r.at(100), {})).to_be_false();
		});

		it("leaves no hold or view standing after release_all, whatever began them", _ {
			LaunchRig r;
			(void)r.section(1, 4, true, 100);
			(void)r.status(4, true, 110);
			r.service.arming().open(120);
			r.service.release_all();
			expect(r.service.held_section().has_value()).to_be_false();
			expect(r.service.status_held()).to_be_false();
			expect(r.service.arming_view()).to_be_false();
		});
	});

	context("the record-arming view", _ {
		it("opens after RECORD is held 500 ms, only when it may, and RECORD's release ends it", _ {
			RecordArming a;
			(void)a.record_button(true, 1000);
			expect(a.tick(1000 + RecordArming::kArmingViewMs - 1, true)).to_be_false();
			expect(a.open_now()).to_be_false();
			expect(a.tick(1000 + RecordArming::kArmingViewMs, false)).to_be_false();
			expect(a.open_now()).to_be_false();
			expect(a.tick(1000 + RecordArming::kArmingViewMs + 1, true)).to_be_true();
			expect(a.open_now()).to_be_true();
			expect(a.record_button(false, 2000)).to_be_true();
			expect(a.open_now()).to_be_false();
			expect(a.record_down()).to_be_false();
		});

		it("opens nothing when RECORD is released before the hold time", _ {
			RecordArming a;
			(void)a.record_button(true, 1000);
			expect(a.record_button(false, 1100)).to_be_false();
			expect(a.tick(2000, true)).to_be_false();
			expect(a.open_now()).to_be_false();
		});

		it("steps its blink while it is open and asks for no timer once it is not", _ {
			RecordArming a;
			a.open(1000);
			const bool first = a.blink_on();
			expect(a.next_due_ms().has_value()).to_be_true();
			expect(a.tick(1000 + RecordArming::kArmingBlinkMs, true)).to_be_true();
			expect(a.blink_on()).not_().to_equal(first);
			a.end();
			expect(a.next_due_ms().has_value()).to_be_false();
			expect(a.tick(5000, true)).to_be_false();
		});

		it("tells its hook each time the view opens and each time it ends, and ends on reset", _ {
			hook_log().clear();
			RecordArming a;
			a.set_change_hook([](bool arming) { hook_log().push_back(arming); });
			a.open(100);
			a.end();
			a.open(200);
			a.reset();
			expect(hook_log()).to_equal(std::vector<bool>{true, false, true, false});
			expect(a.open_now()).to_be_false();
		});
	});

	context("the notices", _ {
		it("says an automation clear only when something was cleared", _ {
			deluge::ui::scenes::spec::PopupCapture capture;
			services::show_lane_cleared(false);
			services::show_lanes_cleared(false);
			expect(capture.seen().size()).to_equal(std::size_t{0});
			services::show_lane_cleared(true);
			expect(capture.seen().size()).to_equal(std::size_t{1});
			services::show_lanes_cleared(true);
			expect(capture.seen().size()).to_equal(std::size_t{2});
		});

		it("says nothing for an instance edit that took", _ {
			deluge::ui::scenes::spec::PopupCapture capture;
			services::show_instance_refusal(std::expected<void, bind::InstanceRefusal>{});
			services::show_track_refusal(std::expected<void, bind::EditRefusal>{}, services::TrackRefusalFrom::Delete);
			expect(capture.seen().size()).to_equal(std::size_t{0});
		});

		it("says the error an instance edit ran into, and a popup for an empty instance moved to the session", _ {
			deluge::ui::scenes::spec::PopupCapture capture;
			services::show_instance_refusal(std::expected<void, bind::InstanceRefusal>{std::unexpect, bind::InstanceRefusal{bind::EditRefusal::NothingThere, bind::ErrorCode{.code = 77}}});
			expect(capture.seen()).to_equal(std::vector<std::string>{"error: 77"});
			services::show_instance_refusal(std::expected<void, bind::InstanceRefusal>{std::unexpect, bind::InstanceRefusal{bind::EditRefusal::EmptyInstance}});
			expect(capture.seen().size()).to_equal(std::size_t{2});
			services::show_instance_refusal(std::expected<void, bind::InstanceRefusal>{std::unexpect, bind::InstanceRefusal{bind::EditRefusal::FinalClip}});
			expect(capture.seen().size()).to_equal(std::size_t{2}); // any other refusal is taken silently
		});
	});

	context("the macro slots", _ {
		it("reads a clip launch whose clip the song does not hold as an unassigned slot", _ {
			const bind::MacroFact missing{.kind = bind::MacroKind::CLIP_LAUNCH, .has_clip = false};
			const bind::MacroFact present{.kind = bind::MacroKind::CLIP_LAUNCH, .has_clip = true};
			expect(static_cast<int>(services::macro_cell(missing, false, false).kind))
			    .to_equal(static_cast<int>(grid::MacroKind::None));
			expect(static_cast<int>(services::macro_cell(present, false, false).kind))
			    .to_equal(static_cast<int>(grid::MacroKind::ClipLaunch));
		});

		it("keeps each slot's kind, and carries the clip's state, the flash phase and the hold", _ {
			expect(static_cast<int>(services::macro_cell({.kind = bind::MacroKind::OUTPUT_CYCLE}, false, false).kind))
			    .to_equal(static_cast<int>(grid::MacroKind::OutputCycle));
			expect(static_cast<int>(services::macro_cell({.kind = bind::MacroKind::SECTION}, false, false).kind))
			    .to_equal(static_cast<int>(grid::MacroKind::Section));
			expect(static_cast<int>(services::macro_cell({.kind = bind::MacroKind::NONE}, false, false).kind))
			    .to_equal(static_cast<int>(grid::MacroKind::None));
			const grid::MacroCell cell = services::macro_cell(
			    {.kind = bind::MacroKind::CLIP_LAUNCH, .has_clip = true, .clip_active = true, .clip_armed = true}, true, true);
			expect(cell.clip_active).to_be_true();
			expect(cell.clip_armed).to_be_true();
			expect(cell.arm_flash).to_be_true();
			expect(cell.held).to_be_true();
		});
	});
});
// clang-format on

DELUGE_SPEC(services_behaviour_spec, services_behaviour)
