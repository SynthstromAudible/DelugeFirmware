/// @file
/// @brief `bind::RootViews::to_automation(AutomationEntry)` and `to_instrument_clip()` through the host, each compared
///        with the legacy view's own gesture on a copy of the song (`ne::TwinRun`); and the automation view's param
///        editor going back to its overview inside the kit's drum change, whoever changed the drum.
///
/// The synth song's rows with notes are on pad rows 1, 3 and 5 (`ne::kNoteRows`). The kit song's three drums are on
/// pad rows 0 to 2.

#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_host/shell_host.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/root_views.h"

#include "definitions_cxx.hpp"
#include "gui/views/automation_root.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_helpers.h"
#include "gui/views/instrument_clip_view.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/set_patch_cable.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"

#include "support/differential/differential.h"
#include "support/note_edit_rig.h"

#include "fakes.h"

#include "cppspec.hpp"

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
using deluge::ui::scenes::bind::AutomationEntry;
using deluge::ui::scenes::bind::ShortcutPad;
using deluge::ui::shell::ButtonId;
using diff::Step;

namespace {

/// @brief The audition column.
constexpr uint8_t kAudition = kDisplayWidth + 1;
/// @brief The velocity shortcut pad: the automation view's note editor, from an audition.
constexpr uint8_t kShortcutX = 15;
constexpr uint8_t kShortcutY = 1;
/// @brief The automation overview's pad for the low-pass filter's frequency.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;
/// @brief The synth song's pad row with notes the auditions hold.
constexpr uint8_t kRow = 3;
/// @brief When each frame compared is read, the same in both runs of a twin.
constexpr uint32_t kFrameMs = 2000;

/// @brief The root views' request performed as the shell performs it, after its tick.
void dispatched() {
	deluge::gui::shell_host::dispatchRootViewOpens();
}

/// @brief The note-editing state, the clip's last selected shortcut and the automation view's editor kind.
std::string entry_state() {
	const Clip* clip = getCurrentClip();
	return std::format("{} | shortcut={},{} type={}", ne::ui_digest(), clip->lastSelectedParamShortcutX,
	                   clip->lastSelectedParamShortcutY, static_cast<int32_t>(automationView.automationParamType));
}

/// @brief The pads and the display at `kFrameMs`, which one run of a twin compares with the other's.
diff::Frame frame_of(ne::TwinRun& run) {
	return run.live.frame(kFrameMs);
}

/// @brief Whether @p a and @p b show the same pads, display, popups and state.
bool same(const diff::Frame& a, const diff::Frame& b) {
	return diff::first_difference(a, b, {}).empty();
}

/// @brief Pad row @p y's drum on the current kit clip.
Drum* drum_on_row(uint8_t y) {
	const NoteRow* row = getCurrentInstrumentClip()->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? row->drum : nullptr;
}

/// @brief @p drum selected on the current kit as a MIDI note's selection makes it (`Kit::possiblySetSelectedDrum…`):
///        not through either view's handlers.
void select_drum_from_outside(Drum* drum) {
	deluge::gui::views::clip_set_selected_drum(drum, true, static_cast<Kit*>(getCurrentClip()->output));
}

/// @brief The current clip's selected param: its table and its target, or "none".
std::string selection() {
	const std::optional<deluge::project::PluginParam>& param = getCurrentClip()->selectedParam;
	if (!param) {
		return "none";
	}
	return std::format("plugin={} space={} id={}", static_cast<int32_t>(param->plugin),
	                   static_cast<int32_t>(param->target.space), param->target.id.value);
}

/// @brief The current clip's last selected shortcut pad.
std::string shortcut() {
	const Clip* clip = getCurrentClip();
	return std::format("{},{}", clip->lastSelectedParamShortcutX, clip->lastSelectedParamShortcutY);
}

/// @brief The automation view's editor as the digest names it: `n` note, `p` param, `o` overview, `-` not the root.
char editor() {
	if (getRootUI() != &automationView) {
		return '-';
	}
	return automationView.inNoteEditor() ? 'n' : automationView.inAutomationEditor() ? 'p' : 'o';
}

} // namespace

// clang-format off
describe automation_entry_group("scenes::bind RootViews, the clip views' switches to each other through the host", $ {
	it("opens the note editor on velocity at the shortcut, the audition held, as the shortcut pad with it does", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kAudition, kRow, true)});
		run.feed({Step::pad(kShortcutX, kShortcutY, true)});
		const std::string legacy = entry_state();
		const diff::Frame legacy_frame = frame_of(run);

		run.begin({Step::pad(kAudition, kRow, true)});
		deluge::gui::shell_host::root_views().to_automation(
		    {.mode = AutomationEntry::Mode::NOTE_VELOCITY,
		     .velocity_shortcut = ShortcutPad{.x = kShortcutX, .y = kShortcutY}});
		expect(ne::ui_letter(getRootUI())).to_equal('i');
		dispatched();

		expect(legacy).to_contain(std::string{"root=t"});
		expect(editor()).to_equal('n');
		expect(static_cast<int32_t>(automationView.automationParamType))
		    .to_equal(static_cast<int32_t>(AutomationParamType::NOTE_VELOCITY));
		expect(getCurrentClip()->lastSelectedParamShortcutX).to_equal(int32_t{kShortcutX});
		expect(getCurrentClip()->lastSelectedParamShortcutY).to_equal(int32_t{kShortcutY});
		expect(deluge::gui::ui::note_edit::row_auditioned(kRow)).to_be_true();
		expect(entry_state()).to_equal(legacy);
		expect(same(frame_of(run), legacy_frame)).to_be_true();
	});

	// `main` opens a kit under affect-entire on the note editor's fold.
	it("opens the note editor for a kit under affect-entire, as the shortcut pad does", _ {
		ne::TwinRun run{ne::SongKind::KIT_AFFECT_ENTIRE};
		run.begin({Step::pad(kAudition, 1, true)});
		run.feed({Step::pad(kShortcutX, kShortcutY, true)});
		const std::string legacy = entry_state();

		run.begin({Step::pad(kAudition, 1, true)});
		deluge::gui::shell_host::root_views().to_automation(
		    {.mode = AutomationEntry::Mode::NOTE_VELOCITY,
		     .velocity_shortcut = ShortcutPad{.x = kShortcutX, .y = kShortcutY}});
		dispatched();

		expect(legacy).to_contain(std::string{"root=t"});
		expect(editor()).to_equal('n');
		expect(entry_state()).to_equal(legacy);
	});

	it("opens the automation view as CLIP does for AutomationEntry{}", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::press(ButtonId::Clip, true), Step::press(ButtonId::Clip, false)});
		const std::string legacy = entry_state();
		const diff::Frame legacy_frame = frame_of(run);

		run.begin();
		deluge::gui::shell_host::root_views().to_automation(AutomationEntry{});
		dispatched();

		expect(legacy).to_contain(std::string{"root=t"});
		expect(entry_state()).to_equal(legacy);
		expect(same(frame_of(run), legacy_frame)).to_be_true();
	});

	it("opens the instrument clip view from the automation view as CLIP there does", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::press(ButtonId::Clip, true), Step::press(ButtonId::Clip, false)});
		const std::string legacy = entry_state();
		const diff::Frame legacy_frame = frame_of(run);

		run.begin();
		expect(ne::ui_letter(getRootUI())).to_equal('t');
		deluge::gui::shell_host::root_views().to_instrument_clip();
		dispatched();

		expect(legacy).to_contain(std::string{"root=i"});
		expect(entry_state()).to_equal(legacy);
		expect(same(frame_of(run), legacy_frame)).to_be_true();
	});

	it("forgets an entry asked for and not yet performed when the UIs are taken down", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		deluge::gui::shell_host::root_views().to_automation(AutomationEntry{.mode = AutomationEntry::Mode::NOTE_VELOCITY});
		deluge::gui::shell_host::forgetRootViewOpens();
		dispatched();
		expect(ne::ui_letter(getRootUI())).to_equal('i');
	});

	it("sends the param editor back to its overview on the frame another audition pad selects another drum", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		           Step::pad(kLpfX, kLpfY, false)});
		expect(editor()).to_equal('p');
		run.feed({Step::pad(kAudition, 2, true)});
		expect(editor()).to_equal('o');
		expect(reinterpret_cast<std::uintptr_t>(static_cast<const Kit*>(getCurrentClip()->output)->selected_drum()))
		    .to_equal(reinterpret_cast<std::uintptr_t>(drum_on_row(2)));
	});

	it("sends the param editor back to its overview as a drum is selected from outside, the selected row kept", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		           Step::pad(kLpfX, kLpfY, false)});
		expect(editor()).to_equal('p');
		const uint8_t selected = deluge::gui::views::clip_selected_row_y();
		select_drum_from_outside(drum_on_row(2));
		expect(editor()).to_equal('o');
		// The session's selected row is the audition's, not the drum's.
		expect(deluge::gui::views::clip_selected_row_y()).to_equal(selected);
	});

	it("keeps the param editor when the same drum is selected again, or with affect-entire on", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		           Step::pad(kLpfX, kLpfY, false)});
		select_drum_from_outside(drum_on_row(0));
		expect(editor()).to_equal('p');

		ne::TwinRun entire{ne::SongKind::KIT_AFFECT_ENTIRE};
		entire.rig.start = ne::Start::AUTOMATION;
		entire.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		              Step::pad(kLpfX, kLpfY, false)});
		expect(editor()).to_equal('p');
		select_drum_from_outside(drum_on_row(2));
		expect(editor()).to_equal('p');
	});

	it("keeps the note editor when the drum is selected from outside", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.begin({Step::pad(kAudition, 1, true), Step::pad(kShortcutX, kShortcutY, true),
		           Step::pad(kShortcutX, kShortcutY, false), Step::pad(kAudition, 1, false)});
		expect(editor()).to_equal('n');
		select_drum_from_outside(drum_on_row(2));
		expect(editor()).to_equal('n');
	});

	it("keeps the param editor for a drum selected while the clip view was the root, once CLIP comes back", _ {
		ne::TwinRun run{ne::SongKind::KIT};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		           Step::pad(kLpfX, kLpfY, false), Step::press(ButtonId::Clip, true), Step::press(ButtonId::Clip, false)});
		expect(ne::ui_letter(getRootUI())).to_equal('i');
		run.feed({Step::pad(kAudition, 2, true), Step::pad(kAudition, 2, false), Step::press(ButtonId::Clip, true),
		          Step::press(ButtonId::Clip, false)});
		(void)frame_of(run);
		expect(editor()).to_equal('p');
	});

	it("opens on the param the address names, from its table: a synth's as the overview's shortcut pad picks it", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kLpfX, kLpfY, true), Step::pad(kLpfX, kLpfY, false)});
		const std::string picked = selection();
		const deluge::project::ParamTarget target = getCurrentClip()->selectedParam->target;

		run.rig.start = ne::Start::CLIP;
		run.begin();
		deluge::gui::shell_host::root_views().to_automation(
		    {.mode = AutomationEntry::Mode::PARAM,
		     .param = deluge::project::ParamAddress::of(
		         deluge::project::OwnerId::instrument(getCurrentClip()->output->id().value_or(0)), target)});
		dispatched();

		expect(picked).to_contain(std::string{"plugin=0 "});
		expect(editor()).to_equal('p');
		expect(selection()).to_equal(picked);
		expect(shortcut()).to_equal(std::format("{},{}", kLpfX, kLpfY));
	});

	it("opens on a synth's cable depth with the cable's source, read from the instrument's table", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		PatchCableSet* set = getCurrentClip()->getCurrentParamManager()->getPatchCableSetAllowJibberish();
		expect(set).not_().to_be_null();
		if (set == nullptr) {
			return;
		}
		expect(static_cast<int32_t>(set->numPatchCables)).not_().to_equal(0);
		if (set->numPatchCables == 0) {
			return;
		}
		const PatchCable& cable = set->patchCables[0];
		const std::optional<deluge::project::PluginParam> depth = deluge::bridge::pluginParamOf(
		    deluge::modulation::params::Kind::PatchCable, PatchCableSet::getParamId(cable.destination, cable.from));
		expect(depth.has_value()).to_be_truthy();
		if (!depth) {
			return;
		}
		deluge::gui::shell_host::root_views().to_automation(
		    {.mode = AutomationEntry::Mode::PARAM,
		     .param = deluge::project::ParamAddress::of(
		         deluge::project::OwnerId::instrument(getCurrentClip()->output->id().value_or(0)), depth->target)});
		dispatched();

		expect(editor()).to_equal('p');
		expect(static_cast<int32_t>(getCurrentClip()->lastSelectedPatchSource))
		    .to_equal(static_cast<int32_t>(cable.from));
		expect(static_cast<int32_t>(cable.from)).not_().to_equal(static_cast<int32_t>(PatchSource::None));
	});

	it("clears a selected cable the menu deleted while the view was away, as the view comes back", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		automation_host_on(&automation_scene_root());
		Clip* const clip = getCurrentClip();
		PatchCableSet* const set = clip->getCurrentParamManager()->getPatchCableSetAllowJibberish();
		expect(set).not_().to_be_null();
		if (set == nullptr || set->numPatchCables == 0) {
			automation_host_on(nullptr);
			return;
		}
		const PatchCable& cable = set->patchCables[0];
		const std::optional<deluge::project::PluginParam> depth = deluge::bridge::pluginParamOf(
		    deluge::modulation::params::Kind::PatchCable, PatchCableSet::getParamId(cable.destination, cable.from));
		expect(depth.has_value()).to_be_truthy();
		if (!depth) {
			automation_host_on(nullptr);
			return;
		}
		clip->selectedParam = *depth;
		// Still held: the selection stays as the view comes back
		automation_scene_root().focusRegained();
		expect(selection()).not_().to_equal(std::string{"none"});
		// The menu's strength page at zero: the cable goes from the model's list (delete-at-zero), the player follows
		// at the next publish
		clip->selectedParam = *depth;
		const deluge::project::ParamAddress address = deluge::project::ParamAddress::of(
		    deluge::project::OwnerId::instrument(clip->output->id().value_or(0)), depth->target, clip->id());
		deluge::edits::SetPatchCable strength{address, 0, deluge::instruments::classic::Polarity::Unipolar};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		expect(deluge::edits::apply(ctx, strength)).to_equal(Error::NONE);
		expect(deluge::edits::cables::index_of_depth(set->cableList(), depth->target.id).has_value()).to_be_false();
		automation_scene_root().focusRegained();
		expect(selection()).to_equal(std::string{"none"});
		automation_host_on(nullptr);
	});

	it("clears a selected cable gone from the model's list before the player follows, as the view comes back", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		automation_host_on(&automation_scene_root());
		Clip* const clip = getCurrentClip();
		PatchCableSet* const set = clip->getCurrentParamManager()->getPatchCableSetAllowJibberish();
		expect(set).not_().to_be_null();
		if (set == nullptr || set->numPatchCables == 0) {
			automation_host_on(nullptr);
			return;
		}
		const PatchCable cable = set->patchCables[0];
		const std::optional<deluge::project::PluginParam> depth = deluge::bridge::pluginParamOf(
		    deluge::modulation::params::Kind::PatchCable, PatchCableSet::getParamId(cable.destination, cable.from));
		const std::optional<size_t> index = deluge::edits::cables::index_in(set->cableList(), cable.from, cable.destination);
		expect(depth.has_value()).to_be_truthy();
		expect(index.has_value()).to_be_truthy();
		if (!depth || !index) {
			automation_host_on(nullptr);
			return;
		}
		clip->selectedParam = *depth;
		const deluge::project::ParamAddress owner{
		    .owner = deluge::project::OwnerId::instrument(clip->output->id().value_or(0)), .clip_id = clip->id()};
		expect(deluge::edits::cables::remove(*currentSong, owner, *index).has_value()).to_be_true();
		// The player has not followed: its compiled cables still hold the one the model's list dropped
		expect(set->getPatchCableIndex(cable.from, cable.destination)).not_().to_equal(uint8_t{255});
		automation_scene_root().focusRegained();
		expect(selection()).to_equal(std::string{"none"});
		deluge::modulation::publishDirtyLanes(true);
		automation_host_on(nullptr);
	});

	it("refreshes the editor for a write to the cable it shows after a cable ahead of it in edit order is removed", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		automation_host_on(&automation_scene_root());
		Clip* const clip = getCurrentClip();
		PatchCableSet* const set = clip->getCurrentParamManager()->getPatchCableSetAllowJibberish();
		expect(set).not_().to_be_null();
		if (set == nullptr || set->numPatchCables == 0) {
			automation_host_on(nullptr);
			return;
		}
		// The cable last in the model's edit order, so a cable removed ahead of it moves it
		const PatchCable* shown = nullptr;
		size_t shown_edit = 0;
		for (int32_t i = 0; i < set->numPatchCables; ++i) {
			const std::optional<size_t> at =
			    deluge::edits::cables::index_in(set->cableList(), set->patchCables[i].from, set->patchCables[i].destination);
			if (at && (shown == nullptr || *at > shown_edit)) {
				shown = &set->patchCables[i];
				shown_edit = *at;
			}
		}
		expect(shown_edit).to_be_greater_than(size_t{0});
		if (shown == nullptr || shown_edit == 0) {
			automation_host_on(nullptr);
			return;
		}
		const std::optional<deluge::project::PluginParam> depth = deluge::bridge::pluginParamOf(
		    deluge::modulation::params::Kind::PatchCable, PatchCableSet::getParamId(shown->destination, shown->from));
		expect(depth.has_value()).to_be_truthy();
		if (!depth) {
			automation_host_on(nullptr);
			return;
		}
		const deluge::project::OwnerId owner = deluge::project::OwnerId::instrument(clip->output->id().value_or(0));
		deluge::gui::shell_host::root_views().to_automation(
		    {.mode = AutomationEntry::Mode::PARAM, .param = deluge::project::ParamAddress::of(owner, depth->target)});
		dispatched();
		expect(automation_is(getRootUI())).to_be_true();
		const deluge::project::ParamAddress shown_at = deluge::project::ParamAddress::of(owner, depth->target, clip->id());
		expect(automation_possibly_refresh_editor_grid(clip, shown_at)).to_be_true();
		// A cable the menu adds: last in the model's edit order, wherever the compile puts it
		const deluge::synth::CableRecord added{PatchSource::Random,
		                                       deluge::synth::CableTarget::param(
		                                           static_cast<uint8_t>(deluge::modulation::params::LOCAL_PAN)),
		                                       deluge::synth::CablePolarity::Bipolar};
		deluge::edits::EditCable add = deluge::edits::EditCable::add({.owner = owner, .clip_id = clip->id()}, added);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		expect(deluge::edits::apply(ctx, add)).to_equal(Error::NONE);
		expect(deluge::edits::cables::index_of_depth(set->cableList(), depth->target.id))
		    .to_equal(std::optional<size_t>{shown_edit});
		expect(automation_possibly_refresh_editor_grid(clip, shown_at)).to_be_true();
		const deluge::project::ParamAddress added_at = deluge::project::ParamAddress::of(
		    owner,
		    deluge::project::engine_target(deluge::bridge::cable_depth(added.source, added.target).value), clip->id());
		expect(automation_possibly_refresh_editor_grid(clip, added_at)).to_be_false();
		// A cable ahead of it removed from the menu: the shown cable moves up a place in edit order
		deluge::edits::EditCable remove = deluge::edits::EditCable::remove({.owner = owner, .clip_id = clip->id()}, 0);
		expect(deluge::edits::apply(ctx, remove)).to_equal(Error::NONE);
		expect(deluge::edits::cables::index_of_depth(set->cableList(), depth->target.id))
		    .to_equal(std::optional<size_t>{shown_edit - 1});
		expect(automation_possibly_refresh_editor_grid(clip, shown_at)).to_be_true();
		automation_host_on(nullptr);
	});

	it("opens a kit's own param from the host chain's table, and a kit row's from the instrument's", _ {
		ne::TwinRun entire{ne::SongKind::KIT_AFFECT_ENTIRE};
		entire.rig.start = ne::Start::AUTOMATION;
		entire.begin({Step::pad(kLpfX, kLpfY, true), Step::pad(kLpfX, kLpfY, false)});
		const std::string kit_picked = selection();
		const deluge::project::ParamTarget kit_target = getCurrentClip()->selectedParam->target;
		entire.rig.start = ne::Start::CLIP;
		entire.begin();
		deluge::gui::shell_host::root_views().to_automation(
		    {.mode = AutomationEntry::Mode::PARAM,
		     .param = deluge::project::ParamAddress::of(
		         deluge::project::OwnerId::instrument(getCurrentClip()->output->id().value_or(0)), kit_target)});
		dispatched();
		expect(kit_picked).to_contain(std::string{"plugin=1 "});
		expect(editor()).to_equal('p');
		expect(selection()).to_equal(kit_picked);

		ne::TwinRun row{ne::SongKind::KIT};
		row.rig.start = ne::Start::AUTOMATION;
		row.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false), Step::pad(kLpfX, kLpfY, true),
		           Step::pad(kLpfX, kLpfY, false)});
		const std::string row_picked = selection();
		const deluge::project::ParamTarget row_target = getCurrentClip()->selectedParam->target;
		row.rig.start = ne::Start::CLIP;
		row.begin({Step::pad(kAudition, 0, true), Step::pad(kAudition, 0, false)});
		deluge::gui::shell_host::root_views().to_automation(
		    {.mode = AutomationEntry::Mode::PARAM,
		     .param = deluge::project::ParamAddress::of(
		         deluge::project::OwnerId::drum(drum_on_row(0)->id().value_or(0)), row_target)});
		dispatched();
		expect(row_picked).to_contain(std::string{"plugin=0 "});
		expect(editor()).to_equal('p');
		expect(selection()).to_equal(row_picked);
	});

	it("opens on the overview with the clip's param and shortcut cleared, where CLIP's arm resumes the param", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.rig.start = ne::Start::AUTOMATION;
		run.begin({Step::pad(kLpfX, kLpfY, true), Step::pad(kLpfX, kLpfY, false), Step::press(ButtonId::Clip, true),
		           Step::press(ButtonId::Clip, false)});
		expect(ne::ui_letter(getRootUI())).to_equal('i');
		expect(selection()).not_().to_equal(std::string{"none"});
		deluge::gui::shell_host::root_views().to_automation({.mode = AutomationEntry::Mode::OVERVIEW});
		dispatched();

		expect(editor()).to_equal('o');
		expect(selection()).to_equal(std::string{"none"});
		expect(shortcut()).to_equal(std::format("{},{}", kNoSelection, kNoSelection));
	});

	it("takes a saved shortcut out of any pad's range as no velocity shortcut, as the int32 compare did", _ {
		using deluge::gui::shell_host::velocity_shortcut_at;
		expect(velocity_shortcut_at(kShortcutX, kShortcutY)).to_be_true();
		expect(velocity_shortcut_at(kShortcutX + 256, kShortcutY)).to_be_false();
		expect(velocity_shortcut_at(kShortcutX - 256, kShortcutY)).to_be_false();
		expect(velocity_shortcut_at(kShortcutX, kShortcutY + 256)).to_be_false();

		// A song saved with such a shortcut and no param: CLIP opens the overview, not the note editor.
		for (const int32_t x : {kShortcutX + 256, kShortcutX - 256}) {
			ne::TwinRun run{ne::SongKind::SYNTH};
			run.begin();
			getCurrentClip()->selectedParam.reset();
			getCurrentClip()->lastSelectedParamShortcutX = x;
			getCurrentClip()->lastSelectedParamShortcutY = kShortcutY;
			run.feed({Step::press(ButtonId::Clip, true), Step::press(ButtonId::Clip, false)});
			expect(editor()).to_equal('o');
		}
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		getCurrentClip()->selectedParam.reset();
		getCurrentClip()->lastSelectedParamShortcutX = kShortcutX;
		getCurrentClip()->lastSelectedParamShortcutY = kShortcutY;
		run.feed({Step::press(ButtonId::Clip, true), Step::press(ButtonId::Clip, false)});
		expect(editor()).to_equal('n');
	});

	it("records each entry's departures from CLIP's arm on the recording fake", _ {
		deluge::ui::scenes::bind::test::RecordingRootViews fake;
		fake.to_automation(AutomationEntry{});
		fake.to_automation({.from = AutomationEntry::From::ARRANGEMENT});
		fake.to_automation({.mode = AutomationEntry::Mode::OVERVIEW});
		fake.to_automation({.mode = AutomationEntry::Mode::NOTE_VELOCITY, .velocity_shortcut = ShortcutPad{.x = 15, .y = 1}});
		expect(fake.calls).to_equal(std::vector<std::string>{"automation", "automation arrangement",
		                                                     "automation overview", "automation velocity 15 1"});
	});
});
// clang-format on

DELUGE_SPEC(automation_entry_spec, automation_entry_group)
