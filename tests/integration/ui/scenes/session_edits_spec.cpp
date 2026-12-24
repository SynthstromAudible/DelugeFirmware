/// @file
/// @brief The host's `SessionEdits` on the eight-clip song: what each edit makes of the song, and each refusal.

#include "definitions_cxx.hpp"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"
#include "project/track_kind.h"
#include "support/outcome_capture.h"
#include "support/popup_capture.h"
#include "support/session_rig.h"

#include "base/notify/outcome.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "gui/ui/shell_host/session_edits.h"
#include "hid/led/indicator_leds.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "support/session_song.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "util/outcome.h"

#include <cstdint>
#include <expected>
#include <string>

#include "cppspec.hpp"
#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"

namespace ss = deluge::ui::test::session;
using deluge::project::ClipAddress;
using deluge::project::TrackKind;
using deluge::test::matchers::calling;
using deluge::ui::scenes::bind::ClipPlace;
using deluge::ui::scenes::bind::EditRefusal;
using deluge::ui::scenes::spec::PopupCapture;

namespace {

ClipAddress clip_at(int32_t index) {
	return ClipAddress{.clip_id = currentSong->live.clips.session_clips[index]->id()};
}

int32_t clip_count() {
	return static_cast<int32_t>(std::ssize(currentSong->live.clips.session_clips));
}

/// @brief The refusal @p r holds, or `NothingThere` standing for "it succeeded" so a failed expectation names one.
template <typename T>
int refusal_of(const std::expected<T, EditRefusal>& r) {
	return r ? -1 : static_cast<int>(r.error());
}

/// @return The line a popup of @p text adds to a capture.
std::string popup_of(deluge::l10n::String text) {
	return std::string{"popup: "} + deluge::l10n::get(text) + "\n";
}

/// @return What @p kind with @p payload shows once the presenters have it, one event per line.
std::string shown_for(deluge::base::notify::OutcomeKind kind, deluge::base::notify::Payload payload) {
	PopupCapture capture;
	deluge::outcome::raise(kind, payload);
	uitest::present_outcomes();
	return capture.seen_text();
}

/// @return What a session edit's refusal for @p why shows.
std::string refused(EditRefusal why) {
	return shown_for(deluge::base::notify::OutcomeKind::SessionEditRefused,
	                 deluge::base::notify::RefusalOutcome{static_cast<uint8_t>(why)});
}

/// @return What a session edit that went on despite @p what shows.
std::string noted(deluge::base::notify::Refusal what) {
	return shown_for(deluge::base::notify::OutcomeKind::SessionEditNoted,
	                 deluge::base::notify::RefusalOutcome{static_cast<uint8_t>(what)});
}

} // namespace

// clang-format off
describe session_edits("scenes/session the host's SessionEdits", $ {
	it("makes a MIDI clip on a new track at a row, in the last clip's section, and acquires a synth's preset first", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		auto& edits = deluge::gui::shell_host::session_edits();
		const auto made = edits.create_clip(TrackKind::MIDI_OUT, ClipPlace{.row = 8});
		expect(refusal_of(made)).to_equal(-1);
		expect(clip_count()).to_equal(9);
		expect(ss::type_letter(*currentSong->live.clips.session_clips[8])).to_equal('m');
		expect(static_cast<int>(currentSong->live.clips.session_clips[8]->section())).to_equal(0);
		expect(refusal_of(edits.create_clip(TrackKind::SYNTH, ClipPlace{.row = 9})))
		    .to_equal(static_cast<int>(EditRefusal::Pending));
	});

	it("puts a clip made above the first row at the top, in the first clip's section, the rows scroll following it", _ {
		ss::Rig rig{ss::SongKind::Boot};
		const int32_t scroll = currentSong->persistentView.songViewYScroll;
		const auto made = deluge::gui::shell_host::session_edits().create_clip(TrackKind::MIDI_OUT, ClipPlace{.row = -1});
		expect(refusal_of(made)).to_equal(-1);
		expect(clip_count()).to_equal(2);
		expect(ss::type_letter(*currentSong->live.clips.session_clips[0])).to_equal('m');
		expect(currentSong->persistentView.songViewYScroll).to_equal(scroll + 1);
	});

	it("clones a named clip into the next section with a numbered name", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		currentSong->live.clips.session_clips[0]->name = "VERSE";
		auto& edits = deluge::gui::shell_host::session_edits();
		const auto made = edits.clone_clip(clip_at(0), ClipPlace{.row = 1});
		expect(refusal_of(made)).to_equal(-1);
		expect(clip_count()).to_equal(9);
		const Clip* copy = currentSong->live.clips.session_clips[1];
		expect(copy->name).to_equal(std::string{"VERSE2"});
		expect(static_cast<int>(copy->section())).to_equal(1);
	});

	it("removes a clip, and refuses the song's last one", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		auto& edits = deluge::gui::shell_host::session_edits();
		expect(refusal_of(edits.remove_clip(clip_at(6)))).to_equal(-1);
		expect(clip_count()).to_equal(7);
		rig.reseed(ss::SongKind::Boot);
		PopupCapture capture;
		expect(refusal_of(edits.remove_clip(clip_at(0)))).to_equal(static_cast<int>(EditRefusal::FinalClip));
		uitest::present_outcomes();
		expect(clip_count()).to_equal(1);
		expect(capture.seen_text()).to_equal(popup_of(deluge::l10n::String::STRING_FOR_CANT_REMOVE_FINAL_CLIP));
	});

	it("halts on a gesture's delete of the song's last clip, which the refusal above leaves no gesture to reach", _ {
		ss::Rig rig{ss::SongKind::Boot};
		Clip* const clip = currentSong->live.clips.session_clips[0];
		to_violate_contract(expect(calling([clip] { currentSong->removeSessionClip(clip, 0, false, true); })),
		                    "a gesture deleted the song's last clip");
	});

	it("refuses the sync-scaling clip, the sync-scaling LED's alert saying why", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			currentSong->setSyncScalingClipRaw(currentSong->live.clips.session_clips[3]);
		}
		indicator_leds::setLedState(IndicatorLED::SYNC_SCALING, false);
		expect(refusal_of(deluge::gui::shell_host::session_edits().remove_clip(clip_at(3))))
		    .to_equal(static_cast<int>(EditRefusal::SyncScalingClip));
		uitest::present_outcomes();
		expect(clip_count()).to_equal(8);
		expect(indicator_leds::getLedBlinkerIndex(IndicatorLED::SYNC_SCALING)).not_().to_equal(255);
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			currentSong->setSyncScalingClipRaw(nullptr);
		}
		indicator_leds::setLedState(IndicatorLED::SYNC_SCALING, false);
	});

	it("turns an empty clip alone on its track into an audio clip, and refuses a track with another clip", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		auto& edits = deluge::gui::shell_host::session_edits();
		expect(refusal_of(edits.convert_to_audio(clip_at(5)))).to_equal(-1);
		expect(ss::type_letter(*currentSong->live.clips.session_clips[5])).to_equal('a');
		PopupCapture capture;
		expect(refusal_of(edits.convert_to_audio(clip_at(0))))
		    .to_equal(static_cast<int>(EditRefusal::InstrumentHasClips));
		uitest::present_outcomes();
		expect(ss::type_letter(*currentSong->live.clips.session_clips[0])).to_equal('s');
		expect(capture.seen_text())
		    .to_equal(popup_of(deluge::l10n::String::STRING_FOR_INSTRUMENTS_WITH_CLIPS_CANT_BE_TURNED_INTO_AUDIO_TRACKS));
	});

	it("a session convert to audio keeps the steps before it, and its undo gives the clip's track back", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		actionLogger.deleteAllLogs();
		auto& edits = deluge::gui::shell_host::session_edits();
		Clip* const clip = currentSong->live.clips.session_clips[5];
		Output* const output = clip->output;
		const char letter = ss::type_letter(*clip);
		expect(edits.delete_clip(clip_at(7)).has_value()).to_equal(true); // a step of its own before the convert
		expect(ss::undo_steps()).to_equal(1);
		expect(refusal_of(edits.convert_to_audio(clip_at(5)))).to_equal(-1);
		expect(ss::type_letter(*currentSong->live.clips.session_clips[5])).to_equal('a');
		expect(ss::undo_steps()).to_equal(2);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(currentSong->live.clips.session_clips[5]).to_equal(clip);
		expect(ss::type_letter(*clip)).to_equal(letter);
		expect(clip->output).to_equal(output);
		expect(ss::undo_steps()).to_equal(1);
	});

	it("places a held clip's instance into the arrangement, a second one after the first", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		auto& edits = deluge::gui::shell_host::session_edits();
		const auto first = edits.insert_into_arrangement(clip_at(2), 0, 0);
		const auto second = edits.insert_into_arrangement(clip_at(2), 0, 0);
		expect(refusal_of(first)).to_equal(-1);
		expect(refusal_of(second)).to_equal(-1);
		if (first && second) {
			expect(first->pos).to_equal(0);
			expect(second->pos).to_equal(first->length);
			expect(second->later_by).to_equal(first->length);
		}
	});

	it("an insert into the arrangement keeps older steps, and its undo removes the instance", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		auto& edits = deluge::gui::shell_host::session_edits();
		Output& output = *currentSong->live.clips.session_clips[2]->output;
		expect(edits.delete_clip(clip_at(7)).has_value()).to_equal(true); // an older step
		const int32_t instances = deluge::model::instances_of(*currentSong, output).size();
		expect(ss::undo_steps()).to_equal(1);

		expect(refusal_of(edits.insert_into_arrangement(clip_at(2), 0, 0))).to_equal(-1);

		expect(deluge::model::instances_of(*currentSong, output).size()).to_equal(instances + 1);
		expect(ss::undo_steps()).to_equal(2);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(deluge::model::instances_of(*currentSong, output).size()).to_equal(instances);
		expect(ss::undo_steps()).to_equal(1);
	});

	it("moves a clip's colour", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		const int16_t before = currentSong->live.clips.session_clips[3]->colourOffset();
		deluge::gui::shell_host::session_edits().shift_clip_colour(clip_at(3), 2);
		expect(static_cast<int>(currentSong->live.clips.session_clips[3]->colourOffset())).to_equal(before + 2);
	});

	it("makes a pending overdub below a clip while the session plays", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		ss::Rig::play();
		const auto made = deluge::gui::shell_host::session_edits().pending_overdub(clip_at(0), 1, false);
		expect(refusal_of(made)).to_equal(-1);
		expect(clip_count()).to_equal(9);
		expect(currentSong->live.clips.session_clips[1]->isPendingOverdub).to_equal(true);
	});

	it("deletes a pending overdub with no step of its own, keeping the history", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		auto& edits = deluge::gui::shell_host::session_edits();
		expect(edits.delete_clip(clip_at(7)).has_value()).to_equal(true); // an older step
		expect(clip_count()).to_equal(7);
		ss::Rig::play();
		expect(refusal_of(edits.pending_overdub(clip_at(0), 1, false))).to_equal(-1);
		expect(currentSong->live.clips.session_clips[1]->isPendingOverdub).to_equal(true);
		const int32_t steps = ss::undo_steps();
		expect(edits.delete_clip(clip_at(1)).has_value()).to_equal(true);
		expect(clip_count()).to_equal(7);
		expect(ss::undo_steps()).to_equal(steps);
		playbackHandler.endPlayback();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(clip_count()).to_equal(8);
	});

	it("shows each refusal's reason, and nothing for a refusal the song shows", _ {
		using deluge::l10n::String;
		expect(refused(EditRefusal::RecordingInProgress)).to_equal(popup_of(String::STRING_FOR_RECORDING_IN_PROGRESS));
		expect(refused(EditRefusal::FinalClip)).to_equal(popup_of(String::STRING_FOR_CANT_REMOVE_FINAL_CLIP));
		expect(refused(EditRefusal::InstrumentHasClips))
		    .to_equal(popup_of(String::STRING_FOR_INSTRUMENTS_WITH_CLIPS_CANT_BE_TURNED_INTO_AUDIO_TRACKS));
		expect(refused(EditRefusal::RecordingToArrangement)).to_equal(popup_of(String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
		expect(refused(EditRefusal::OverdubWhileSoloing))
		    .to_equal(popup_of(String::STRING_FOR_CANT_CREATE_OVERDUB_WHILE_CLIPS_SOLOING));
		expect(refused(EditRefusal::BreachesMaxLength))
		    .to_equal(popup_of(String::STRING_FOR_CLIP_WOULD_BREACH_MAX_ARRANGEMENT_LENGTH));
		expect(refused(EditRefusal::CantConvertType)).to_equal(popup_of(String::STRING_FOR_CANT_CONVERT_TYPE));
		expect(refused(EditRefusal::NothingThere)).to_equal(std::string{});
		expect(refused(EditRefusal::SyncScalingClip)).to_equal(std::string{});
	});

	it("says a copy was made, and that switching to a track failed", _ {
		expect(noted(deluge::base::notify::Refusal::Copied)).to_equal(std::string{"popup: COPIED\n"});
		expect(noted(deluge::base::notify::Refusal::SwitchingToTrackFailed))
		    .to_equal(popup_of(deluge::l10n::String::STRING_FOR_SWITCHING_TO_TRACK_FAILED));
	});

	it("shows a session edit's failure as its error", _ {
		expect(shown_for(deluge::base::notify::OutcomeKind::Failed,
		                 deluge::base::notify::FailureOutcome{static_cast<int16_t>(Error::INSUFFICIENT_RAM),
		                                                      deluge::base::notify::Where::SessionEdit, 0}))
		    .to_equal("error: " + std::to_string(static_cast<int>(Error::INSUFFICIENT_RAM)) + "\n");
	});
});
// clang-format on

DELUGE_SPEC(session_edits_spec, session_edits)
