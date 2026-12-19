/// @file
/// @brief The automation fakes of `support/automation_fakes.h`: each answers from the fields it is given, and the
///        recording selection's call lands in the facts' selection.

#include "project/interpolation.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/automation_facts.h"

#include "support/automation_fakes.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/root_views.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace project = deluge::project;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::scenes::spec::FakeAutomationFacts;
using deluge::ui::scenes::spec::RecordingAutomationEdits;
using deluge::ui::scenes::spec::RecordingAutomationSelection;

namespace {

constexpr project::ParamTarget kTarget = project::engine_target(105);

} // namespace

// clang-format off
describe automation_fakes_group("the automation fakes the lane's specs reuse", $ {
	it("answers FakeAutomationFacts' lane, knob and label by address, none for an address it does not hold", _ {
		FakeAutomationFacts fake;
		const project::ParamAddress held = project::ParamAddress::of(project::OwnerId::instrument(4), kTarget, 9);
		const project::ParamAddress other = project::ParamAddress::of(project::OwnerId::instrument(5), kTarget, 9);
		fake.lanes.push_back({held, bind::LaneFacts{.automated = true, .effective_length = 192}});
		fake.knobs.push_back({held, 12});
		fake.labels.push_back({held, "Pan"});
		const std::optional<bind::LaneFacts> lane = fake.lane(held, {.x_scroll = 24, .x_zoom = 12});
		expect(lane.has_value()).to_be_true();
		if (lane) {
			expect(lane->effective_length).to_equal(192);
		}
		expect(fake.last_window.has_value()).to_be_true();
		if (fake.last_window) {
			expect(fake.last_window->x_scroll).to_equal(24);
		}
		expect(fake.lane(other, {}).has_value()).to_be_false();
		expect(fake.knob_at(held, 0)).to_equal(std::optional<int32_t>{12});
		expect(fake.knob_at(other, 0).has_value()).to_be_false();
		expect(fake.label(held).name).to_equal(std::string{"Pan"});
		expect(fake.label(other).name).to_equal(std::string{});
	});

	it("finds FakeAutomationFacts' shortcut on its grid and splits a range's value text", _ {
		FakeAutomationFacts fake;
		fake.grid[6][3] = kTarget;
		const std::optional<bind::ShortcutPad> pad = fake.shortcut_of(fake.owner, kTarget);
		expect(pad.has_value()).to_be_true();
		if (pad) {
			expect(pad->x).to_equal(uint8_t{6});
			expect(pad->y).to_equal(uint8_t{3});
		}
		expect(fake.shortcut_of(fake.owner, project::engine_target(1)).has_value()).to_be_false();
		const bind::ValueText range = fake.value_text({}, -3, 4);
		expect(range.left).to_equal(std::string{"L: -3"});
		expect(range.right).to_equal(std::optional<std::string>{"R: 4"});
		expect(fake.value_text({}, 7, std::nullopt).right.has_value()).to_be_false();
	});

	it("keeps the fake's selection as its recording selection writes it", _ {
		FakeAutomationFacts fake;
		RecordingAutomationSelection selection{fake};
		selection.select_param(fake.owner, kTarget, std::nullopt);
		expect(fake.selected(fake.owner)).to_equal(std::optional{kTarget});
		expect(selection.calls.size()).to_equal(size_t{1});
	});

	it("records each of RecordingAutomationEdits' calls as a line, and answers its refusals as told", _ {
		RecordingAutomationEdits edits;
		const project::ParamAddress lane = project::ParamAddress::of(project::OwnerId::instrument(4), kTarget, 9);
		edits.write_region(lane, {.pos = 72, .length = 24}, 9, project::Interpolation::step());
		edits.fill_linear(lane, {.pos = 48, .knob = -46}, {.pos = 216, .knob = 46}, {.x_scroll = 0, .x_zoom = 24},
		                  project::Interpolation::from_toggle(true));
		edits.pastes = false;
		expect(edits.copy(lane, {.x_scroll = 0, .x_zoom = 24})).to_equal(bind::CopyResult::Copied);
		expect(edits.paste(lane, {.x_scroll = 384, .x_zoom = 24})).to_equal(bind::PasteResult::Skipped);
		expect(edits.calls).to_equal(std::vector<std::string>{
		    "write 2:4/0:105 72+24 knob=9 in=0 out=0",
		    "fill 2:4/0:105 -46@48 -> 46@216 0/24 in=1 out=1",
		    "copy 2:4/0:105 0/24",
		    "paste 2:4/0:105 384/24",
		});
	});
});
// clang-format on

DELUGE_SPEC(automation_fakes_spec, automation_fakes_group)
