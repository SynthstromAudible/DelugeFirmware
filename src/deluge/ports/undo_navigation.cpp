#include "ports/undo_navigation.h"

#include "app/hosts.h"
#include "app/root_view.h"
#include "base/notify/dirty_set.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/action/step_views.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "ports/arranger_root.h"
#include "ports/automation_view.h"
#include "ports/instrument_clip_view.h"
#include "ports/legacy_ui_modes.h"
#include "ports/session_root.h"
#include "ports/undo_record.h"
#include "ports/view.h"
#include "project/edit_keep_alive.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"
#include "util/functions.h"

import std.compat;

namespace deluge::gui::ui {
namespace {

namespace kinds = deluge::ui::scenes::root_kind;
using deluge::ports::view::RootKind;

/// @brief Undo's restored clip scroll, @p scroll ticks, taken up by the clip view that is current: the audio clip,
///        automation or instrument clip view, each as a navigation restored. The song's zoom is already restored.
void restore_clip_scroll(int32_t scroll) {
	const bool audio = deluge::ports::view::current_is(kinds::kAudioClip);
	const bool automation = deluge::ports::view::current_is(kinds::kAutomation);
	const bool instrument = deluge::ports::view::current_is(kinds::kInstrumentClip);
	if (audio || automation || instrument) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
	}
	if (audio) {
		deluge::app::root_navigation_restored();
	}
	else if (automation) {
		automation_navigation_restored();
	}
	else if (instrument) {
		instrumentClipNavigationRestored();
	}
	deluge::base::notify::raise(deluge::base::notify::Dirty::ClipNavigation);
}

/// @return @p clip's view state now: an instrument clip's, none for another kind. A kit's selected row the kit does
///         not hold is let go of.
std::optional<ClipViewMemo> memo_of(::Clip& clip) {
	if (clip.type != ClipType::INSTRUMENT) {
		return std::nullopt;
	}
	auto& instrument_clip = static_cast<::InstrumentClip&>(clip);
	ClipViewMemo memo{.clip = clip.id(),
	                  .affect_entire = instrument_clip.affectEntire,
	                  .wrap_editing = instrument_clip.wrapEditing,
	                  .wrap_edit_level = instrument_clip.wrapEditLevel};
	memo.y_scroll[BEFORE] = instrument_clip.yScroll;
	if (clip.output->type == OutputType::KIT) {
		Kit* const kit = static_cast<Kit*>(clip.output);
		if (kit->selected_drum() != nullptr) {
			if (!kit->holds(kit->selected_drum())) {
				kit->select_drum(nullptr); // a selection the kit does not hold
			}
			else {
				memo.selected_drum = kit->selected_drum()->id();
			}
		}
	}
	return memo;
}

/// @brief Puts @p memo back on @p clip, its scroll as it was at @p time; the gold knobs follow a kit's selected row
///        that changed while they edit that row, not the whole clip.
void restore(const ClipViewMemo& memo, ::InstrumentClip& clip, TimeType time) {
	clip.yScroll = memo.y_scroll[time];
	clip.affectEntire = memo.affect_entire;
	clip.wrapEditing = memo.wrap_editing;
	clip.wrapEditLevel = memo.wrap_edit_level;
	if (clip.output->type != OutputType::KIT) {
		return;
	}
	Kit* const kit = static_cast<Kit*>(clip.output);
	Drum* const before = kit->selected_drum();
	kit->select_drum(memo.selected_drum ? kit->drumWithId(*memo.selected_drum) : nullptr);
	if (!clip.affectEntire && before != kit->selected_drum()) {
		project::edit_keep_alive().request_focus(clip.id());
		base::notify::raise(base::notify::Dirty::ModTarget);
	}
}

/// @brief The song-wide view now, as the step's view @p time.
void take_song_view(UndoView& view, TimeType time) {
	const auto& persistent = currentSong->persistentView;
	view.song_y_scroll[time] = currentSong->getYScrollSongViewWithoutPendingOverdubs();
	view.clip_x_scroll[time] = persistent.xScroll[NAVIGATION_CLIP];
	view.clip_x_zoom[time] = static_cast<int32_t>(persistent.xZoom[NAVIGATION_CLIP]);
	view.arranger_y_scroll[time] = persistent.arrangementYScroll;
	view.arranger_x_scroll[time] = persistent.xScroll[NAVIGATION_ARRANGEMENT];
	view.arranger_x_zoom[time] = static_cast<int32_t>(persistent.xZoom[NAVIGATION_ARRANGEMENT]);
}

/// The one animation an undo or redo shows, at most.
enum class Animation {
	NONE,
	SCROLL,
	ZOOM,
	CLIP_MINDER_TO_SESSION,
	SESSION_TO_CLIP_MINDER,
	ENTER_KEYBOARD_VIEW,
	EXIT_KEYBOARD_VIEW,
	CHANGE_CLIP,
	CLIP_MINDER_TO_ARRANGEMENT,
	ARRANGEMENT_TO_CLIP_MINDER,
	SESSION_TO_ARRANGEMENT,
	ARRANGEMENT_TO_SESSION,
	ENTER_AUTOMATION_VIEW,
	EXIT_AUTOMATION_VIEW,
};

/// @brief The UI's half of undo: its record of where each step was made, and the navigation around a revert.
class UndoNavigation final : public ::deluge::model::StepViews {
public:
	bool opened(uint32_t step) override {
		try {
			UndoView view{.root = deluge::ports::view::root_kind(),
			              .affect_entire = currentSong->persistentView.affectEntire,
			              .triplets_on = currentSong->persistentView.tripletsOn,
			              .triplets_level = currentSong->persistentView.tripletsLevel};
			for (::Clip* clip : AllClips::everywhere(currentSong)) {
				if (const std::optional<ClipViewMemo> memo = memo_of(*clip)) {
					view.clips.push_back(*memo);
				}
			}
			take_song_view(view, BEFORE);
			(void)record_.add(step, std::move(view));
		} catch (deluge::exception&) {
			return false; // no room for the step's view: no step
		}
		return true;
	}

	void updated(uint32_t step) override {
		UndoView* const view = record_.find(step);
		if (view == nullptr) {
			return;
		}
		// Each kept clip's scroll after the step, by id. This runs at every recorded note: the states were taken in
		// the walk's order, so each clip is looked for where the last one was found first
		auto& clips = view->clips;
		std::size_t expected = 0;
		for (::Clip* clip : AllClips::everywhere(currentSong)) {
			if (clip->type != ClipType::INSTRUMENT || clips.empty()) {
				continue;
			}
			const uint32_t id = clip->id();
			std::size_t at = expected < clips.size() && clips[expected].clip == id ? expected : clips.size();
			for (std::size_t i = 0; at == clips.size() && i < clips.size(); i++) {
				if (clips[i].clip == id) {
					at = i;
				}
			}
			if (at < clips.size()) {
				clips[at].y_scroll[AFTER] = static_cast<::InstrumentClip*>(clip)->yScroll;
				expected = at + 1;
			}
		}
		take_song_view(*view, AFTER);
	}

	void clip_scroll_home(uint32_t step) override {
		if (UndoView* const view = record_.find(step)) {
			view->clip_x_scroll = {0, 0};
		}
	}

	void clip_y_scroll_before(uint32_t step, ::deluge::project::ClipId clip, int32_t y_scroll) override {
		UndoView* const view = record_.find(step);
		if (view == nullptr) {
			return;
		}
		for (ClipViewMemo& memo : view->clips) {
			if (memo.clip == std::to_underlying(clip)) {
				if (!memo.edit_moved_y_scroll) { // the step's first edit to move it had the scroll from before
					memo.y_scroll[BEFORE] = y_scroll;
					memo.edit_moved_y_scroll = true;
				}
				return;
			}
		}
	}

	void dropped(uint32_t step) override { record_.forget(step); }

	[[nodiscard]] std::size_t memory_bytes(uint32_t step) const override { return record_.memory_bytes(step); }

	void heads_changed() override { send_step_gates(); }

	void reverting(const ::deluge::model::RevertNote& note) override;
	void reverted(const ::deluge::model::RevertNote& note) override;

	UndoRecord& record() { return record_; }

private:
	UndoRecord record_;

	// What the revert's first half decided, for its second.
	Animation animation_ = Animation::NONE;
	::Clip* step_clip_ = nullptr;
	std::vector<std::size_t> states_after_revert_;
};

void UndoNavigation::reverting(const ::deluge::model::RevertNote& note) {
	animation_ = Animation::NONE;
	states_after_revert_.clear();
	// The step's clip and its clips' view states, by id: those the song holds now are brought back before the revert,
	// where undo's animations draw them; those the revert brings back, after it
	step_clip_ = note.current_clip ? currentSong->clipForId(std::to_underlying(*note.current_clip)) : nullptr;
	if (!note.navigate) {
		return;
	}
	UndoView* const view = record_.find(note.step);
	if (view == nullptr) {
		// A step the record does not hold navigates nowhere: only the current clip, the song's, comes back
		if (step_clip_ != nullptr) {
			currentSong->setCurrentClip(step_clip_);
		}
		return;
	}
	const TimeType time = note.time;
	try {
		states_after_revert_.reserve(view->clips.size());
	} catch (deluge::exception&) {
		// No room: clips the revert brings back keep the view state they had
	}

	auto& persistent = currentSong->persistentView;
	const uint32_t arrangerZoomBeforeTransition = persistent.xZoom[NAVIGATION_ARRANGEMENT];

	// If it's an arrangement record action...
	if (note.type == ActionType::ARRANGEMENT_RECORD) {
		// If user is in song view or arranger view, just stay in that UI.
		if (deluge::ports::view::current_is(kinds::kArranger) || deluge::ports::view::current_is(kinds::kSession)) {
			view->root = deluge::ports::view::root_kind();

			// If in arranger view, don't go scrolling anywhere - that'd just visually confuse things
			if (deluge::ports::view::current_is(kinds::kArranger)) {
				view->arranger_x_scroll[time] = persistent.xScroll[NAVIGATION_ARRANGEMENT];
			}
		}
	}
	const std::optional<RootKind> made_in = view->root;

	// We only want to display one animation

	// A browser can undo its preview while still open. Restore the data underneath it without navigating away or
	// treating the overlay as a timeline screen for scroll/zoom animations. A step whose clip the song does not hold
	// now (the revert may bring it back) takes no animation: they enter or change to that clip
	const bool step_clip_held = !note.current_clip || step_clip_ != nullptr;
	Animation whichAnimation = Animation::NONE;
	if (note.update_visually && deluge::ports::view::root_takes_input() && step_clip_held) {

		// Switching between session / arranger
		if (made_in == kinds::kSession && deluge::ports::view::current_is(kinds::kArranger)) {
			whichAnimation = Animation::ARRANGEMENT_TO_SESSION;
		}
		else if (made_in == kinds::kArranger && deluge::ports::view::current_is(kinds::kSession)) {
			whichAnimation = Animation::SESSION_TO_ARRANGEMENT;
		}

		// Switching between session and clip view
		else if (made_in == kinds::kSession && deluge::ports::view::clip_screen_current()) {
			whichAnimation = Animation::CLIP_MINDER_TO_SESSION;
		}
		else if (deluge::ports::view::clip_minder(made_in) && deluge::ports::view::current_is(kinds::kSession)) {
			whichAnimation = Animation::SESSION_TO_CLIP_MINDER;
		}

		// Entering / exiting arranger
		else if (made_in == kinds::kArranger && deluge::ports::view::clip_screen_current()) {
			whichAnimation = Animation::CLIP_MINDER_TO_ARRANGEMENT;
		}
		else if (deluge::ports::view::clip_minder(made_in) && deluge::ports::view::current_is(kinds::kArranger)) {
			whichAnimation = Animation::ARRANGEMENT_TO_CLIP_MINDER;
		}

		// Then entering or exiting keyboard view
		else if (made_in == kinds::kKeyboard && !deluge::ports::view::current_is(kinds::kKeyboard)) {
			whichAnimation = Animation::ENTER_KEYBOARD_VIEW;
		}
		else if (made_in != kinds::kKeyboard && deluge::ports::view::current_is(kinds::kKeyboard)) {
			whichAnimation = Animation::EXIT_KEYBOARD_VIEW;
		}

		// Then entering or exiting automation view
		else if (made_in == kinds::kAutomation && !deluge::ports::view::current_is(kinds::kAutomation)) {
			whichAnimation = Animation::ENTER_AUTOMATION_VIEW;
		}
		else if (made_in != kinds::kAutomation && deluge::ports::view::current_is(kinds::kAutomation)) {
			whichAnimation = Animation::EXIT_AUTOMATION_VIEW;
		}

		// Or if we've changed Clip but ended up back in the same view...
		else if (deluge::ports::view::clip_screen_current() && getCurrentClip() != step_clip_) {
			whichAnimation = Animation::CHANGE_CLIP;
		}

		// Or if none of those is happening, we might like to do a horizontal zoom or scroll - only if [vertical
		// scroll isn't changed], and we're not on keyboard view
		else if (!deluge::ports::view::current_is(kinds::kKeyboard)) {
			if (deluge::ports::view::current_is(kinds::kArranger)) {
				if (static_cast<int32_t>(persistent.xZoom[NAVIGATION_ARRANGEMENT]) != view->arranger_x_zoom[time]) {
					whichAnimation = Animation::ZOOM;
				}
				else if (persistent.xScroll[NAVIGATION_ARRANGEMENT] != view->arranger_x_scroll[time]) {
					whichAnimation = Animation::SCROLL;
				}
			}
			else {
				if (static_cast<int32_t>(persistent.xZoom[NAVIGATION_CLIP]) != view->clip_x_zoom[time]) {
					whichAnimation = Animation::ZOOM;
				}
				else if (persistent.xScroll[NAVIGATION_CLIP] != view->clip_x_scroll[time]) {
					whichAnimation = Animation::SCROLL;
				}
			}
		}
	}

	// Change some stuff that'll need to get changed in any case
	persistent.xZoom[NAVIGATION_CLIP] = view->clip_x_zoom[time];
	persistent.xZoom[NAVIGATION_ARRANGEMENT] = view->arranger_x_zoom[time];

	// Restore states of each Clip
	for (std::size_t i = 0; i < view->clips.size(); i++) {
		const ClipViewMemo& memo = view->clips[i];
		::Clip* const clip = currentSong->clipForId(memo.clip);
		if (clip == nullptr) {
			if (states_after_revert_.size() < states_after_revert_.capacity()) {
				states_after_revert_.push_back(i);
			}
		}
		else if (clip->type == ClipType::INSTRUMENT) {
			restore(memo, *static_cast<::InstrumentClip*>(clip), time);
		}
	}

	// Vertical scroll
	persistent.songViewYScroll = view->song_y_scroll[time];
	persistent.arrangementYScroll = view->arranger_y_scroll[time];

	// Other stuff
	persistent.affectEntire = view->affect_entire;
	persistent.tripletsOn = view->triplets_on;
	persistent.tripletsLevel = view->triplets_level;

	// Now do the animation we decided on - for animations which we prefer to set up before reverting the actual action
	if (whichAnimation == Animation::SCROLL && deluge::ports::view::current_is(kinds::kArranger)
	    && !arrangerInitiateXScroll(view->arranger_x_scroll[time])) {
		whichAnimation = Animation::NONE;
	}
	if (whichAnimation != Animation::SCROLL || !deluge::ports::view::current_is(kinds::kArranger)) {
		if (!deluge::ports::view::current_is(kinds::kArranger) || whichAnimation != Animation::ZOOM) {
			// Have to do this if we didn't do the actual scroll animation yet some scrolling happened
			persistent.xScroll[NAVIGATION_ARRANGEMENT] = view->arranger_x_scroll[time];
		}
	}

	if (whichAnimation == Animation::SCROLL && !deluge::ports::view::current_is(kinds::kArranger)) {
		restore_clip_scroll(view->clip_x_scroll[time]);
	}
	else if (deluge::ports::view::current_is(kinds::kArranger) || whichAnimation != Animation::ZOOM) {
		// Have to do this if we didn't do the actual scroll animation yet some scrolling happened
		persistent.xScroll[NAVIGATION_CLIP] = view->clip_x_scroll[time];
	}

	animation_ = whichAnimation;
	if (whichAnimation == Animation::ZOOM) {
		if (deluge::ports::view::current_is(kinds::kArranger)) {
			arrangerInitiateXZoom(howMuchMoreMagnitude(view->arranger_x_zoom[time], arrangerZoomBeforeTransition),
			                      view->arranger_x_scroll[time], arrangerZoomBeforeTransition);
		}
		else {
			restore_clip_scroll(view->clip_x_scroll[time]);
		}
	}
	else if (whichAnimation == Animation::CLIP_MINDER_TO_SESSION) {
		sessionTransitionToSessionView();
	}
	else if (whichAnimation == Animation::SESSION_TO_CLIP_MINDER && step_clip_ == nullptr) {
		animation_ = Animation::NONE; // no clip to go into
	}
	// The transition into a clip starts once the records are back (reverted()): the clip is current through the revert
	// as the step's clip, as every other revert makes it

	// Swap currentClip over. Can only do this after calling transitionToSessionView()
	if (step_clip_ != nullptr) { // none for a song not yet in a clip view, or a clip the revert brings back
		currentSong->setCurrentClip(step_clip_);
	}
}

void UndoNavigation::reverted(const ::deluge::model::RevertNote& note) {
	if (!note.navigate) {
		// No view comes back, but a scroll the step's edit moved with its rows does: the rows are back where they were
		if (const UndoView* const view = record_.find(note.step)) {
			for (const ClipViewMemo& memo : view->clips) {
				::Clip* const clip = memo.edit_moved_y_scroll ? currentSong->clipForId(memo.clip) : nullptr;
				if (clip != nullptr && clip->type == ClipType::INSTRUMENT) {
					static_cast<::InstrumentClip*>(clip)->yScroll = memo.y_scroll[note.time];
				}
			}
		}
		return;
	}
	// The clips the revert brought back: their view states, and the step's clip if it was one of them
	if (const UndoView* const view = record_.find(note.step)) {
		for (const std::size_t i : states_after_revert_) {
			const ClipViewMemo& memo = view->clips[i];
			::Clip* const clip = currentSong->clipForId(memo.clip);
			if (clip != nullptr && clip->type == ClipType::INSTRUMENT) {
				restore(memo, *static_cast<::InstrumentClip*>(clip), note.time);
			}
		}
	}
	states_after_revert_.clear();
	if (step_clip_ == nullptr && note.current_clip) {
		if (::Clip* const clip = currentSong->clipForId(std::to_underlying(*note.current_clip))) {
			currentSong->setCurrentClip(clip);
		}
	}

	const UndoView* const view = record_.find(note.step);
	const std::optional<RootKind> made_in = view != nullptr ? view->root : std::nullopt;
	// Some "animations", we prefer to do after we've reverted the action
	switch (std::exchange(animation_, Animation::NONE)) {
	case Animation::ENTER_KEYBOARD_VIEW:
		(void)deluge::app::change_root(kinds::kKeyboard);
		break;
	case Animation::EXIT_KEYBOARD_VIEW:
		(void)deluge::app::change_root(getCurrentClip()->onAutomationClipView ? kinds::kAutomation
		                                                                      : kinds::kInstrumentClip);
		break;
	case Animation::ENTER_AUTOMATION_VIEW:
		(void)deluge::app::change_root(kinds::kAutomation);
		break;
	case Animation::EXIT_AUTOMATION_VIEW:
		automation_reset_shortcut_blinking();
		if (getCurrentClip()->type == ClipType::INSTRUMENT) {
			(void)deluge::app::change_root(kinds::kInstrumentClip);
		}
		else {
			(void)deluge::app::change_root(kinds::kAudioClip);
		}
		break;
	case Animation::CHANGE_CLIP:
		// A step made under no root (none was open) stays in the view on screen
		if (made_in && !deluge::ports::view::current_is(*made_in)) {
			deluge::app::change_root(*made_in);
		}
		else {
			// The view whose clip changed under it takes it up, as its focus coming back does.
			deluge::app::root_focus_regained();
			// if changing clips, the section / clip name may need to be refreshed on the display
			deluge::ports::view::redraw_screen();
			// The view stays but its clip changed under it: the pads redraw for the clip now current
			deluge::ports::view::redraw_grid();
		}
		break;
	case Animation::CLIP_MINDER_TO_ARRANGEMENT:
	case Animation::SESSION_TO_ARRANGEMENT:
		arrangerOpenAsRoot();
		break;
	case Animation::ARRANGEMENT_TO_CLIP_MINDER:
		if (getCurrentClip()->type == ClipType::AUDIO) {
			(void)deluge::app::change_root(kinds::kAudioClip);
		}
		else if (getCurrentInstrumentClip()->onKeyboardScreen) {
			(void)deluge::app::change_root(kinds::kKeyboard);
		}
		else if (getCurrentClip()->onAutomationClipView) {
			(void)deluge::app::change_root(kinds::kAutomation);
		}
		else {
			(void)deluge::app::change_root(kinds::kInstrumentClip);
		}
		break;
	case Animation::ARRANGEMENT_TO_SESSION:
		(void)deluge::app::change_root(kinds::kSession);
		break;
	case Animation::SESSION_TO_CLIP_MINDER:
		// Into the step's clip once its records are back: its rows are laid out by the key and the mode they went
		// back to. The clip is found again, for the revert may have taken it away
		if (::Clip* const clip =
		        note.current_clip ? currentSong->clipForId(std::to_underlying(*note.current_clip)) : nullptr) {
			sessionTransitionToViewForClip(clip);
		}
		break;
	default:
		break;
	}
}

/// What an undo or redo works with held.
constexpr deluge::ports::view::Gestures kReversionGestures{
    deluge::ports::view::Gesture::Auditioning, deluge::ports::view::Gesture::ArrangementRowHeld,
    deluge::ports::view::Gesture::XEncoderHeld, deluge::ports::view::Gesture::ClipHeld};

/// An undo or redo runs only from an unobstructed root, in one of those modes, not while the root refuses it, and not
/// during a record count-in or a stem export, whose modes the list does not name.
bool reversionAllowed() {
	if (!deluge::ports::view::root_takes_input() || deluge::ports::view::root_refuses_reversion()) {
		return false;
	}
	return deluge::ports::view::held_within(kReversionGestures) && !engine_mode_active();
}

UndoNavigation& navigation() {
	PLACE_SDRAM_DATA static UndoNavigation navigation;
	return navigation;
}

} // namespace

void installUndoNavigation() {
	actionLogger.set_step_views(&navigation());
	actionLogger.set_reversion_gate(&reversionAllowed);
	send_step_gates();
}

UndoRecord& undo_record() {
	return navigation().record();
}

UndoView* undo_view(const Action& step) {
	return navigation().record().find(step.id);
}

void note_clip_y_scroll_after(const Action& step, const InstrumentClip& clip) {
	UndoView* const view = undo_view(step);
	if (view == nullptr) {
		return;
	}
	for (ClipViewMemo& memo : view->clips) {
		if (memo.clip == clip.id()) {
			memo.y_scroll[AFTER] = clip.yScroll;
			return;
		}
	}
}

void send_step_gates() {
	if (actionLogger.step_views() != &navigation()) {
		actionLogger.set_step_gates(std::nullopt); // no record: every step's root is the one on screen
		return;
	}
	const std::optional<RootKind> root = deluge::ports::view::root_kind();
	const bool no_mode = deluge::ports::view::none_held();
	ActionLogger::StepGates gates;
	// The record is the frontend's, keyed by the steps' ids: a step it holds was made on its root
	const auto made_here = [&](commands::StepId step) {
		const UndoView* const view = navigation().record().find(step);
		return view != nullptr && view->root == root;
	};
	commands::History& steps = ::deluge::model::history();
	const std::optional<commands::StepId> heads[2] = {steps.next_undo(), steps.next_redo()};
	if (heads[BEFORE] && made_here(*heads[BEFORE])) {
		gates.joinable = *heads[BEFORE];
	}
	for (const TimeType time : {BEFORE, AFTER}) {
		if (heads[time] && (no_mode || made_here(*heads[time]))) {
			gates.revertible[time] = *heads[time];
		}
	}
	actionLogger.set_step_gates(gates);
}

} // namespace deluge::gui::ui
