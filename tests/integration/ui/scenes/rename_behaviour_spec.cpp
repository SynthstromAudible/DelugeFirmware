/// @file
/// @brief When the MIDI CC name can be edited and what a committed name does: only a real controller of a MIDI clip's
///        owner can be renamed, the editor opens on the label the user gave and not on a default, and a commit goes to
///        the automation edits' rename. Driven on the target table and the scene directly, over recording fakes.

#include "support/automation_fakes.h"

#include "project/clip_address.h"
#include "project/midi_command.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/rename/rename_scene.h"

#include <cstdint>
#include <optional>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.scene;

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace rn = deluge::ui::scenes::rename;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::spec::FakeAutomationFacts;
using deluge::ui::scenes::spec::RecordingAutomationEdits;

/// The CC the external mod wheel arrives on, which no label can be given to.
constexpr uint8_t kModWheelCc = 1;

/// @brief A MIDI clip's CC 74, labelled "Cutoff", over recording fakes.
struct CcCase {
	FakeAutomationFacts facts;
	RecordingAutomationEdits edits;
	MenuContext ctx{};

	explicit CcCase(uint8_t cc = 74) {
		facts.owner = bind::LaneOwner{.owner = {}, .source = bind::ParamSource::Midi};
		facts.cc_labels = {{74, "Cutoff"}};
		ctx.ports.automation = &facts;
		ctx.ports.automation_edits = &edits;
		ctx.addresses.clip = deluge::project::ClipAddress{.clip_id = 7};
		ctx.midi_cc = cc;
	}
};

} // namespace

// clang-format off
describe rename_cc_behaviour("renaming a MIDI CC", $ {
	it("can be renamed for a real controller of a MIDI clip", _ {
		CcCase c;
		expect(rn::target(rn::TargetId::MidiCc).can(c.ctx)).to_be_true();
	});

	it("refuses every CC number past the real controllers, which are not labelled", _ {
		for (const int32_t cc : {deluge::project::kNumRealCcNumbers, deluge::project::kNumRealCcNumbers + 1, 127}) {
			CcCase c{static_cast<uint8_t>(cc)};
			expect(rn::target(rn::TargetId::MidiCc).can(c.ctx)).to_be_false(std::to_string(cc));
		}
		CcCase last{static_cast<uint8_t>(deluge::project::kNumRealCcNumbers - 1)};
		expect(rn::target(rn::TargetId::MidiCc).can(last.ctx)).to_be_true("the last real controller can");
	});

	it("refuses the external mod wheel", _ {
		CcCase c{kModWheelCc};
		expect(rn::target(rn::TargetId::MidiCc).can(c.ctx)).to_be_false();
	});

	it("refuses a clip whose owner is not MIDI", _ {
		CcCase c;
		c.facts.owner.source = bind::ParamSource::Sound;
		expect(rn::target(rn::TargetId::MidiCc).can(c.ctx)).to_be_false();
	});

	it("refuses with no clip, no CC chosen or no automation port", _ {
		{
			CcCase c;
			c.ctx.addresses.clip.reset();
			expect(rn::target(rn::TargetId::MidiCc).can(c.ctx)).to_be_false("no clip");
		}
		{
			CcCase c;
			c.ctx.midi_cc.reset();
			expect(rn::target(rn::TargetId::MidiCc).can(c.ctx)).to_be_false("no CC");
		}
		{
			CcCase c;
			c.ctx.ports.automation = nullptr;
			expect(rn::target(rn::TargetId::MidiCc).can(c.ctx)).to_be_false("no port");
		}
	});

	it("opens the editor on the label the user gave, and on nothing for a CC with none", _ {
		CcCase named;
		expect(rn::target(rn::TargetId::MidiCc).read(named.ctx)).to_equal(std::string{"Cutoff"});
		CcCase unnamed{75};
		expect(rn::target(rn::TargetId::MidiCc).read(unnamed.ctx)).to_equal(std::string{});
	});

	it("renames through the automation edits, for the owner and CC the menu names", _ {
		CcCase c;
		expect(rn::target(rn::TargetId::MidiCc).write(c.ctx, "Brightness")).to_be_true();
		expect(c.edits.calls.size()).to_equal(std::size_t{1});
		expect(c.edits.calls[0]).to_equal(std::string{"rename 0:0 cc74 Brightness"});
	});

	it("writes nothing for a CC that cannot be renamed, or when the edits refuse", _ {
		{
			CcCase c{kModWheelCc};
			expect(rn::target(rn::TargetId::MidiCc).write(c.ctx, "X")).to_be_false();
			expect(c.edits.calls.empty()).to_be_true();
		}
		{
			CcCase c;
			c.edits.renames = false;
			expect(rn::target(rn::TargetId::MidiCc).write(c.ctx, "X")).to_be_false();
		}
		{
			CcCase c;
			c.ctx.ports.automation_edits = nullptr;
			expect(rn::target(rn::TargetId::MidiCc).write(c.ctx, "X")).to_be_false();
		}
	});

	it("does not open the editor for a CC that cannot be renamed, and opens it on the label otherwise", _ {
		{
			CcCase c{kModWheelCc};
			rn::rename_scene().open(c.ctx);
			expect(rn::rename_scene().on_enter(deluge::ui::shell::SceneId{
			           rn::kRenameSceneKind, static_cast<uint16_t>(rn::TargetId::MidiCc)}))
			    .to_be_false();
		}
		CcCase c;
		rn::rename_scene().open(c.ctx);
		expect(rn::rename_scene().on_enter(deluge::ui::shell::SceneId{
		           rn::kRenameSceneKind, static_cast<uint16_t>(rn::TargetId::MidiCc)}))
		    .to_be_true();
		expect(std::string{rn::rename_scene().entered_text()}).to_equal(std::string{"Cutoff"});
		rn::rename_scene().on_exit();
	});
});
    // clang-format on

    DELUGE_SPEC(rename_behaviour_spec, rename_cc_behaviour)
