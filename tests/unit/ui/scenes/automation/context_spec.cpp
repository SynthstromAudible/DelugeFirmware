#include "ui/scenes/automation/context.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

using namespace deluge::ui::scenes::automation;

static_assert(capabilities(ContextKind::INSTRUMENT_CLIP).note_editor);
static_assert(!capabilities(ContextKind::ARRANGEMENT).note_editor);

// clang-format off
describe automation_context("automation::AutomationContext", ${
	it("offers the note editor only over an instrument clip", _ {
		expect(AutomationContext{.kind = ContextKind::INSTRUMENT_CLIP}.allows(Mode::NOTE)).to_be_true();
		expect(AutomationContext{.kind = ContextKind::AUDIO_CLIP}.allows(Mode::NOTE)).to_be_false();
		expect(AutomationContext{.kind = ContextKind::ARRANGEMENT}.allows(Mode::NOTE)).to_be_false();
		for (const auto k : {ContextKind::INSTRUMENT_CLIP, ContextKind::AUDIO_CLIP, ContextKind::ARRANGEMENT}) {
			expect(AutomationContext{.kind = k}.allows(Mode::OVERVIEW)).to_be_true();
			expect(AutomationContext{.kind = k}.allows(Mode::PARAM)).to_be_true();
		}
	});

	it("takes the arrangement's timeline and the tracks' sidebar in the arrangement", _ {
		const auto& a = capabilities(ContextKind::ARRANGEMENT);
		expect(a.timeline).to_equal(Timeline::ARRANGEMENT);
		expect(a.sidebar).to_equal(SidebarKind::TRACKS);
		expect(a.type_buttons).to_be_false();
		expect(a.length_arms).to_be_false();
		expect(a.clip_button).to_equal(Leave::ARRANGER);
		expect(a.session_button).to_equal(Leave::ARRANGER);
		expect(a.keyboard_button).to_equal(Leave::PERFORMANCE);
	});

	it("refuses the keyboard over an audio clip and opens it over an instrument clip", _ {
		expect(capabilities(ContextKind::AUDIO_CLIP).keyboard_button).to_equal(Leave::REFUSED);
		expect(capabilities(ContextKind::INSTRUMENT_CLIP).keyboard_button).to_equal(Leave::KEYBOARD);
		expect(capabilities(ContextKind::AUDIO_CLIP).type_buttons).to_be_false();
	});

	it("adds the length arms only over an audio clip", _ {
		expect(capabilities(ContextKind::AUDIO_CLIP).length_arms).to_be_true();
		expect(capabilities(ContextKind::INSTRUMENT_CLIP).length_arms).to_be_false();
		expect(capabilities(ContextKind::AUDIO_CLIP).clip_button).to_equal(Leave::AUDIO_CLIP);
	});
});
// clang-format on

DELUGE_SPEC(context_spec, automation_context)
