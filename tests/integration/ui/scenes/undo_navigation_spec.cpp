/// @file
/// @brief Undo's navigation is the UI's: the action logger names each step by its id and tells the UI's step views
///        (`model::StepViews`) when one opens, updates, goes and reverts; the UI keeps where each was made
///        (`ports/undo_record.h`) and takes the user back there (`ports/undo_navigation.h`).
///
/// Main's step held its root view, the scrolls and zooms, triplets, affect-entire and each clip's view state, and its
/// revert navigated from them (`origin/main:src/deluge/model/action/action_logger.cpp` `revertAction`). The examples
/// here hold the UI to the same navigation: which root an undo goes back to, the scroll it puts back, the arrangement
/// record's exception, and the two gates main read the step's root for (joining the open step; refusing a revert
/// that would change the view while a UI mode is on).

#include "app/hosts.h"
#include "app/root_view.h"
#include "app/ui_host.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/step_views.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/change_scale.h"
#include "model/edits/edit.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/set_song_settings.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "ports/arranger_root.h"
#include "ports/engine_host.h"
#include "ports/session_root.h"
#include "ports/undo_navigation.h"
#include "ports/undo_record.h"
#include "ports/view.h"
#include "project/topology/ids.h"
#include "support/current_song.h"
#include "support/held_gestures.h"
#include "support/root_view_is.h"
#include "support/scale_presets.h"
#include "support/session_rig.h"
#include "support/session_song.h"
#include "ui/scenes/root_kinds.h"
#include "util/menu_entry.h"

#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.gesture;

namespace {

namespace session_rig = deluge::ui::test::session;
namespace ports = deluge::ports;

[[nodiscard]] int yes(bool v) {
	return v ? 1 : 0;
}

/// @brief Takes the UIs down after each example, and puts the UI's step views back.
struct Guard {
	Guard() { ports::installEngineHost(); }
	Guard(const Guard&) = delete;
	Guard& operator=(const Guard&) = delete;
	~Guard() {
		deluge::app::take_down_uis();
		deluge::ui::scenes::spec::stage({});
		deluge::app::ui_host().shell().stack().reset();
		deluge::app::cancel_wake();
		actionLogger.deleteAllLogs();
		ports::installEngineHost();
	}
};

/// The eight-clip song's clip @p i.
::Clip* clip_at(int32_t i) {
	return currentSong->live.clips.session_clips[i];
}

/// @brief The song view as the root, opened.
bool session_root() {
	deluge::app::seat_root(deluge::ui::scenes::root_kind::kSession);
	return deluge::app::open_root_view(deluge::ui::scenes::root_kind::kSession);
}

/// @brief The instrument clip view as the root, on @p clip.
void clip_root(::Clip* clip) {
	currentSong->setCurrentClip(clip);
	deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
}

/// @brief A step of @p type opened now, as an edit opens one.
Action* open_step(ActionType type = ActionType::NOTE_EDIT, ActionAddition addition = ActionAddition::NOT_ALLOWED) {
	return actionLogger.getNewAction(type, addition);
}

/// @return How many steps there are to undo.
int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		++n;
	}
	return n;
}

/// @return How many steps there are to redo.
int32_t redo_steps() {
	int32_t n = 0;
	for (const Action* step = actionLogger.firstAction[AFTER]; step != nullptr; step = step->nextAction) {
		++n;
	}
	return n;
}

/// @return The root the record keeps step @p step made under; none when it keeps no view for it.
std::optional<deluge::ui::shell::SceneKind> made_under(const Action& step) {
	const deluge::gui::ui::UndoView* const view = deluge::gui::ui::undo_view(step);
	return view != nullptr ? view->root : std::nullopt;
}

/// @brief Step views that log what the logger tells them and keep nothing: the logger's half alone.
class LoggedViews final : public deluge::model::StepViews {
public:
	bool room = true;
	std::vector<std::string> log;
	/// The tempo each revert half met: proves which side of the step's records it ran on.
	std::vector<uint32_t> tempo_seen;
	/// The song's scale mode each revert half met.
	std::vector<uint16_t> mode_seen;

	bool opened(uint32_t step) override {
		log.push_back("opened " + std::to_string(step));
		return room;
	}
	void updated(uint32_t step) override { log.push_back("updated " + std::to_string(step)); }
	void clip_scroll_home(uint32_t step) override { log.push_back("home " + std::to_string(step)); }
	void clip_y_scroll_before(uint32_t step, deluge::project::ClipId /*clip*/, int32_t /*y_scroll*/) override {
		log.push_back("scroll before " + std::to_string(step));
	}
	void dropped(uint32_t step) override { log.push_back("dropped " + std::to_string(step)); }
	[[nodiscard]] std::size_t memory_bytes(uint32_t /*step*/) const override { return 0; }
	void heads_changed() override {}
	void reverting(const deluge::model::RevertNote& note) override {
		log.push_back(std::format("reverting {} t={} nav={} vis={}", note.step, static_cast<int>(note.time),
		                          yes(note.navigate), yes(note.update_visually)));
		tempo_seen.push_back(currentSong->getTimePerTimerTickRounded());
		mode_seen.push_back(currentSong->project.scale.key.mode.bits());
	}
	void reverted(const deluge::model::RevertNote& note) override {
		log.push_back(std::format("reverted {} t={}", note.step, static_cast<int>(note.time)));
		tempo_seen.push_back(currentSong->getTimePerTimerTickRounded());
		mode_seen.push_back(currentSong->project.scale.key.mode.bits());
	}
};

/// @brief Installs @p views for the scope, the UI's own back after it.
struct ViewsInstalled {
	explicit ViewsInstalled(deluge::model::StepViews* views) {
		actionLogger.set_step_views(views);
		actionLogger.set_step_gates(std::nullopt);
	}
	~ViewsInstalled() { ports::installEngineHost(); }
	ViewsInstalled(const ViewsInstalled&) = delete;
	ViewsInstalled& operator=(const ViewsInstalled&) = delete;
};

} // namespace

// clang-format off
describe undo_navigation_logger("the logger's half: step ids and the views it tells", $ {
	it("tells the step views each step it opens, updates and drops, by the step's id", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		LoggedViews views;
		ViewsInstalled installed{&views};
		Action* const first = open_step();
		Action* const second = open_step();
		expect(first).not_().to_be_null();
		expect(second).not_().to_be_null();
		const std::string a = std::to_string(first->id);
		const std::string b = std::to_string(second->id);
		expect(a).not_().to_equal(b, "each step its own id");
		actionLogger.deleteAllLogs();
		expect(views.log).to_equal(std::vector<std::string>{"opened " + a, "updated " + a, "opened " + b, "updated " + b,
		                                                    "dropped " + b, "dropped " + a});
	});

	it("opens no step when the step views have no room for its view", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		LoggedViews views;
		views.room = false;
		ViewsInstalled installed{&views};
		expect(open_step()).to_be_null();
		expect(undo_steps()).to_equal(0);
	});

	it("calls the step views before the step's records revert and after, with its id and what the revert asked", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		LoggedViews views;
		ViewsInstalled installed{&views};
		const uint32_t tempo = currentSong->getTimePerTimerTickRounded();
		const uint64_t after = uint64_t{tempo * 2} << 32;
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::SetSongSettings tempo_edit{[after](Song& song) { song.setTimePerTimerTick(after); }};
		(void)deluge::edits::apply(ctx, tempo_edit,
		                           {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::NOT_ALLOWED});
		const uint32_t id = actionLogger.firstAction[BEFORE]->id;
		views.log.clear();
		expect(actionLogger.revert(BEFORE)).to_equal(true);
		expect(actionLogger.revert(AFTER, false, false)).to_equal(true);
		const std::string s = std::to_string(id);
		expect(views.log).to_equal(std::vector<std::string>{"reverting " + s + " t=0 nav=1 vis=1", "reverted " + s + " t=0",
		                                                    "reverting " + s + " t=1 nav=0 vis=0", "reverted " + s + " t=1"});
		expect(views.tempo_seen).to_equal(std::vector<uint32_t>{tempo * 2, tempo, tempo, tempo * 2});
	});

	// Main's step held the scale mode it opened in and put it back in its navigation, before the records reverted
	// (`origin/main:src/deluge/model/action/action_logger.cpp` `revertAction`), so an undo's transition into a clip
	// drew its rows in it from the first frame. The scale change's records hold the mode now, and a step reverts them
	// between the views' two calls: the transition into a clip starts in the second, from the rows as the revert
	// leaves them, and no record is put back ahead of the others.
	it("reverts the scale mode between the views' two calls, undo and redo alike", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		LoggedViews views;
		ViewsInstalled installed{&views};
		const uint16_t before = currentSong->project.scale.key.mode.bits();
		expect(deluge::edits::change_scale(*currentSong, deluge::edits::scale::SetPresetScale{
		                                                     .scale = deluge::test::preset("pentatonicMinor")}))
		    .to_equal(Error::NONE);
		const uint16_t after = currentSong->project.scale.key.mode.bits();
		expect(after).not_().to_equal(before);
		expect(actionLogger.revert(BEFORE)).to_equal(true);
		expect(actionLogger.revert(AFTER)).to_equal(true);
		expect(views.mode_seen).to_equal(std::vector<uint16_t>{after, before, before, after});
		views.mode_seen.clear();
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true, "an undo with no navigation");
		expect(views.mode_seen).to_equal(std::vector<uint16_t>{after, before});
	});

	// Main's revert with no root UI: its navigation's model writes, no animation, and the current clip set
	// (`origin/main:src/deluge/model/action/action_logger.cpp` `revertAction` with `getRootUI()` null). The view
	// writes are the UI's now; the current clip, the song's, still comes back.
	it("brings back only the step's current clip with no step views installed", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		ViewsInstalled installed{nullptr};
		currentSong->setCurrentClip(clip_at(0));
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
		expect(open_step()).not_().to_be_null();
		currentSong->setCurrentClip(clip_at(2));
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 96;
		expect(actionLogger.revert(BEFORE)).to_equal(true);
		expect(currentSong->getCurrentClip()).to_equal(clip_at(0));
		expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_equal(96);
	});
});

describe undo_navigation_gate("the logger's gate on undo and redo", $ {
	it("asks the UI's gate each time, and lets a reversion run with no gate and a song", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		actionLogger.set_reversion_gate(nullptr);
		expect(actionLogger.allowedToDoReversion()).to_equal(true, "no gate");
		actionLogger.set_reversion_gate(+[] { return false; });
		expect(actionLogger.allowedToDoReversion()).to_equal(false, "the gate refuses");
		actionLogger.set_reversion_gate(+[] { return true; });
		expect(actionLogger.allowedToDoReversion()).to_equal(true, "the gate allows");
		Song* const saved = currentSong;
		deluge::test::make_current(nullptr);
		expect(actionLogger.allowedToDoReversion()).to_equal(false, "no song");
		deluge::test::make_current(saved);
	});
});

describe undo_navigation_ui("the UI's half: where each step was made, and the way back to it", $ {
	it("takes an undo in the song view back to the clip view the step was made in, at its scroll", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_root(clip_at(0));
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
		expect(open_step()).not_().to_be_null();
		expect(session_root()).to_equal(true);
		currentSong->setCurrentClip(clip_at(2));
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 192;
		expect(actionLogger.revert(BEFORE)).to_equal(true);
		expect(currentSong->getCurrentClip()).to_equal(clip_at(0), "the step's clip current");
		expect(session_rig::view_digest()).not_().to_contain(std::string{"anim=-"});
		expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_equal(0);
	});

	it("takes an undo in a clip view back to the arranger the step was made in", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		currentSong->setCurrentClip(clip_at(0));
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		expect(open_step(ActionType::CLIP_INSTANCE_EDIT)).not_().to_be_null();
		clip_root(clip_at(0));
		expect(actionLogger.revert(BEFORE)).to_equal(true);
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kArranger)).to_be_true();
	});

	it("goes back to the keyboard for a step made there, and leaves it for one made in the clip view", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		currentSong->setCurrentClip(clip_at(0));
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kKeyboard);
		expect(open_step()).not_().to_be_null();
		clip_root(clip_at(0));
		expect(open_step()).not_().to_be_null();
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kKeyboard);
		expect(actionLogger.revert(BEFORE)).to_equal(true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip}, "out of the keyboard");
		expect(actionLogger.revert(BEFORE)).to_equal(true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kKeyboard}, "into the keyboard");
	});

	// An arrangement record's undo stays in the song view or the arranger (A5), and the arranger keeps its scroll.
	it("keeps the song view, and the arranger and its scroll, for an arrangement record's undo", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_root(clip_at(0));
		Action* const step = open_step(ActionType::ARRANGEMENT_RECORD);
		expect(step).not_().to_be_null();
		expect(session_root()).to_equal(true);
		expect(actionLogger.revert(BEFORE)).to_equal(true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession});
		expect(session_rig::view_digest()).to_contain(std::string{"anim=-"});
		expect(made_under(*step)).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession}, "the record now names the song view");

		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] = 768;
		expect(actionLogger.revert(AFTER)).to_equal(true);
		expect(deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kArranger)).to_be_true();
		expect(currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]).to_equal(768);
	});

	it("navigates nowhere for a step the record does not hold, and brings back only its current clip", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_root(clip_at(0));
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
		Action* const step = open_step();
		expect(step).not_().to_be_null();
		deluge::gui::ui::undo_record().forget(step->id);
		expect(session_root()).to_equal(true);
		currentSong->setCurrentClip(clip_at(2));
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 192;
		expect(actionLogger.revert(BEFORE)).to_equal(true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession});
		expect(session_rig::view_digest()).to_contain(std::string{"anim=-"});
		expect(currentSong->getCurrentClip()).to_equal(clip_at(0));
		expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_equal(192);
	});

	// A menu's own edit opens its step with the menu up; the step is the root's under it, as main's took
	// `getRootUI()` (`origin/main:src/deluge/gui/ui/ui.h`). A MIDI-made step opens through the same `getNewAction` and
	// takes the root the same way.
	it("keeps the root under a menu as the view a menu's edit was made in", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_root(clip_at(0));
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_equal(true);
		Action* const step =
		    actionLogger.getNewAction(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, ActionAddition::ALLOWED);
		expect(step).not_().to_be_null();
		expect(made_under(*step)).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
	});

	// A2: the open step takes more only under the root it was made in.
	it("joins the open step only under the root it was made in", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_root(clip_at(0));
		Action* const first = open_step(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, ActionAddition::ALLOWED);
		expect(open_step(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, ActionAddition::ALLOWED)).to_equal(first, "joined in its view");
		expect(session_root()).to_equal(true);
		clip_root(clip_at(0));
		expect(open_step(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, ActionAddition::ALLOWED)).to_equal(first, "joined back in its view");
		expect(session_root()).to_equal(true);
		Action* const second = open_step(ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, ActionAddition::ALLOWED);
		expect(second).not_().to_equal(first, "a step of its own in another view");
		expect(undo_steps()).to_equal(2);
	});

	// A4: a revert that would change the view is refused while a UI mode is on.
	it("refuses a revert that would change the view while a UI mode is on, and allows one in the same view", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_root(clip_at(0));
		expect(open_step()).not_().to_be_null();
		expect(session_root()).to_equal(true);
		expect(open_step()).not_().to_be_null();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::ClipHeld});
		expect(actionLogger.revert(BEFORE)).to_equal(true, "the song view's own step");
		expect(actionLogger.revert(BEFORE)).to_equal(false, "the clip view's, refused");
		expect(undo_steps()).to_equal(1);
		deluge::ui::scenes::spec::stage({});
		expect(actionLogger.revert(BEFORE)).to_equal(true, "allowed with no mode");
	});

	it("lets an undo or redo run only from an unobstructed root, in the modes that allow one", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		expect(actionLogger.allowedToDoReversion()).to_equal(true, "the root, no mode");
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		expect(actionLogger.allowedToDoReversion()).to_equal(true, "auditioning");
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::NotesHeld});
		expect(actionLogger.allowedToDoReversion()).to_equal(false, "a gesture that refuses");
		deluge::ui::scenes::spec::stage({});
		expect(actionLogger.allowedToDoReversion()).to_equal(true);
	});

	it("puts back each step's scroll through undos and redos, repeated and interleaved, and drops the redo half", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_root(clip_at(0));
		auto& scroll = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
		scroll = 0;
		Action* const first = open_step();
		scroll = 96;
		actionLogger.updateAction(first);
		Action* const second = open_step();
		scroll = 192;
		actionLogger.updateAction(second);
		expect(deluge::gui::ui::undo_record().size()).to_equal(std::size_t{2});
		const auto undo = [] { return actionLogger.revert(BEFORE); };
		const auto redo = [] { return actionLogger.revert(AFTER); };
		expect(undo()).to_equal(true);
		expect(scroll).to_equal(96);
		expect(undo()).to_equal(true);
		expect(scroll).to_equal(0);
		expect(redo()).to_equal(true);
		expect(scroll).to_equal(96);
		expect(undo()).to_equal(true);
		expect(scroll).to_equal(0);
		expect(redo()).to_equal(true);
		expect(redo()).to_equal(true);
		expect(scroll).to_equal(192);
		expect(undo()).to_equal(true);
		expect(scroll).to_equal(96);
		expect(open_step()).not_().to_be_null();
		expect(redo_steps()).to_equal(0);
		expect(deluge::gui::ui::undo_record().size()).to_equal(std::size_t{2}, "one per step the logger holds");
	});

	it("keeps its record across the UIs taken down, and none once a song load drops the steps", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_root(clip_at(0));
		Action* const step = open_step();
		expect(step).not_().to_be_null();
		deluge::app::take_down_uis();
		expect(made_under(*step)).to_equal(std::optional{deluge::ui::scenes::root_kind::kInstrumentClip});
		actionLogger.deleteAllLogs();
		expect(deluge::gui::ui::undo_record().size()).to_equal(std::size_t{0});
	});

	// Under a menu the undo restores the data and the step's clip and draws no animation, as main's did.
	it("brings back the step's clip and scroll under a menu over the root, with no change of view", _ {
		Guard guard;
		session_rig::Rig r{session_rig::SongKind::EightClips};
		clip_root(clip_at(0));
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
		expect(open_step()).not_().to_be_null();
		expect(session_root()).to_equal(true);
		currentSong->setCurrentClip(clip_at(2));
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 192;
		expect(deluge::gui::ui::openMenu(nullptr, 0, false, true, true, false)).to_equal(true);
		expect(actionLogger.revert(BEFORE)).to_equal(true);
		expect(deluge::ui::scenes::spec::app_root_kind()).to_equal(std::optional{deluge::ui::scenes::root_kind::kSession});
		expect(session_rig::view_digest()).to_contain(std::string{"anim=-"});
		expect(currentSong->getCurrentClip()).to_equal(clip_at(0));
		expect(currentSong->persistentView.xScroll[NAVIGATION_CLIP]).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(undo_navigation_spec, undo_navigation_logger, undo_navigation_gate, undo_navigation_ui)
