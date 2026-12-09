#include "ui/scenes/automation/context.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

using namespace deluge::ui::scenes::automation;

static_assert(capabilities(ContextKind::InstrumentClip).note_editor);
static_assert(!capabilities(ContextKind::Arrangement).note_editor);

// clang-format off
describe automation_context("automation::AutomationContext", ${
	it("offers the note editor only over an instrument clip", _ {
		expect(AutomationContext{.kind = ContextKind::InstrumentClip}.allows(Mode::Note)).to_be_true();
		expect(AutomationContext{.kind = ContextKind::AudioClip}.allows(Mode::Note)).to_be_false();
		expect(AutomationContext{.kind = ContextKind::Arrangement}.allows(Mode::Note)).to_be_false();
		for (const auto k : {ContextKind::InstrumentClip, ContextKind::AudioClip, ContextKind::Arrangement}) {
			expect(AutomationContext{.kind = k}.allows(Mode::Overview)).to_be_true();
			expect(AutomationContext{.kind = k}.allows(Mode::Param)).to_be_true();
		}
	});

	it("takes the arrangement's timeline and the tracks' sidebar in the arrangement", _ {
		const auto& a = capabilities(ContextKind::Arrangement);
		expect(a.timeline).to_equal(Timeline::Arrangement);
		expect(a.sidebar).to_equal(SidebarKind::Tracks);
		expect(a.type_buttons).to_be_false();
		expect(a.length_arms).to_be_false();
		expect(a.clip_button).to_equal(Leave::Arranger);
		expect(a.session_button).to_equal(Leave::Arranger);
		expect(a.keyboard_button).to_equal(Leave::Performance);
	});

	it("gives the arrangement the song's key, the follow mode, the song's menu and AFFECT ENTIRE lit", _ {
		const auto& a = capabilities(ContextKind::Arrangement);
		expect(a.vertical).to_equal(Vertical::SongKey);
		expect(a.cross_screen).to_equal(CrossScreen::Follow);
		expect(a.menu_root).to_equal(MenuRoot::Song);
		expect(a.affect_entire_lit).to_be_true();
		for (const auto k : {ContextKind::InstrumentClip, ContextKind::AudioClip}) {
			const auto& c = capabilities(k);
			expect(c.cross_screen).to_equal(CrossScreen::NoteEditorWrap);
			expect(c.menu_root).to_equal(MenuRoot::Clip);
			expect(c.affect_entire_lit).to_be_false();
		}
		expect(capabilities(ContextKind::InstrumentClip).vertical).to_equal(Vertical::ClipRows);
		expect(capabilities(ContextKind::AudioClip).vertical).to_equal(Vertical::Nothing);
	});

	it("refuses the keyboard over an audio clip and opens it over an instrument clip", _ {
		expect(capabilities(ContextKind::AudioClip).keyboard_button).to_equal(Leave::Refused);
		expect(capabilities(ContextKind::InstrumentClip).keyboard_button).to_equal(Leave::Keyboard);
		expect(capabilities(ContextKind::AudioClip).type_buttons).to_be_false();
	});

	it("adds the length arms only over an audio clip", _ {
		expect(capabilities(ContextKind::AudioClip).length_arms).to_be_true();
		expect(capabilities(ContextKind::InstrumentClip).length_arms).to_be_false();
		expect(capabilities(ContextKind::AudioClip).clip_button).to_equal(Leave::AudioClip);
	});
});
// clang-format on

DELUGE_SPEC(context_spec, automation_context)
