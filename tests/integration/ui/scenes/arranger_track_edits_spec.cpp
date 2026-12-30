/// @file
/// @brief `TrackEdits`' track-addressed members over the running app, on a song of four tracks: a type change, a
///        preset step, a conversion to audio, a move, a deletion and a new track, each leaving the literals below,
///        which the base's arranger's own gestures (before its arms called the host) left too. On
///        `tests/fixtures/card-preset-load.card`.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/arrangement_edits.h"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/track_edits.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/session_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/track_edits.h"
#include "model/instrument/instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/note.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "storage/load/instrument_load.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_edits.h"

#include "support/arranger_rig.h"
#include "support/outcome_capture.h"
#include "support/popup_capture.h"
#include "support/preset_card.h"
#include "support/session_song.h"
#include "support/song_fixture.h"
#include "support/track_digests.h"

#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "modulation/action/action_type.h"
#include "project/track_kind.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.project.change_feed;

namespace bind = deluge::ui::scenes::bind;
namespace spec = deluge::ui::scenes::spec;
namespace ss = deluge::ui::test::session;
namespace ar = deluge::ui::test::arranger;
using deluge::project::TrackId;
using deluge::project::TrackKind;
using deluge::ui::scenes::bind::EditRefusal;

namespace {

/// @return The type of each step the undo log holds, newest first: a new track is one TRACK_EDIT step.
std::vector<ActionType> step_types() {
	std::vector<ActionType> types;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		types.push_back(a->type);
	}
	return types;
}

/// @brief A song of four tracks, in its order (bottom of the arranger up): a MIDI track on channel 5 with no clip, a
///        MIDI track on channel 0, a kit with a note, and an empty synth; each clip active on its track, the
///        arranger the root, its rows from the bottom, nothing held, the undo log empty.
struct FourTracks {
	spec::SongFixture f;

	FourTracks() : f{spec::make_synth_song()} {
		spec::write_load_presets();
		spec::make_current(f.song);
		InstrumentClip* const kit = ss::detail::add_instrument_clip(f.song, OutputType::KIT, 0);
		spec::SongFixture kit_fixture{.song = f.song, .clip = kit, .instrument = static_cast<Instrument*>(kit->output)};
		(void)spec::add_drum<SoundDrum>(kit_fixture);
		NoteRow& row = kit->noteRows[0];
		if (const auto i = row.write_notes().insert_sorted(0)) {
			row.write_notes()[*i] = deluge::project::new_note(row.notes()[*i].pos, 24, static_cast<uint8_t>(64));
		}
		(void)ss::detail::add_instrument_clip(f.song, OutputType::MIDI_OUT, 0);
		Instrument* const clipless = StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, 5, 0);
		f.song->addOutput(clipless);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		clipless->setupWithoutActiveClip(setupModelStackWithSong(memory, f.song));
		deluge::model::clip_writes::adopt_all(*f.song);
		deluge::bridge::refresh_topology(*f.song);
		for (Clip* clip : f.song->live.clips.session_clips) {
			if (clip->output->getActiveClip() == nullptr) {
				(void)clip->output->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, clip),
				                                  PgmChangeSend::NEVER);
			}
		}
		f.song->setCurrentClip(f.clip);
		f.song->persistentView.arrangementYScroll = 0;
		nullifyUIs();
		setRootUILowLevel(&arrangerView); // an undo step opens only on a root view
		currentUIMode = UI_MODE_NONE;
		actionLogger.deleteAllLogs();
	}
	FourTracks(const FourTracks&) = delete;
	FourTracks& operator=(const FourTracks&) = delete;
	~FourTracks() {
		nullifyUIs();
		actionLogger.deleteAllLogs();
	}

	/// @brief The track at @p place in the song's order.
	[[nodiscard]] Output* at(int32_t place) const {
		Output* output = f.song->live.media.first_output;
		for (int32_t i = 0; i < place && output != nullptr; ++i) {
			output = output->next;
		}
		return output;
	}
	[[nodiscard]] TrackId track(int32_t place) const { return TrackId{at(place)->id().value_or(0)}; }

	/// @brief Each track in the song's order: its type's letter, then a MIDI track's channel or another's name.
	[[nodiscard]] std::string order() const {
		std::string text;
		for (const Output* output = f.song->live.media.first_output; output != nullptr; output = output->next) {
			switch (output->type) {
			case OutputType::MIDI_OUT:
				text += std::format("m{} ", static_cast<const NonAudioInstrument*>(output)->getChannel());
				break;
			case OutputType::KIT:
				text += "k" + output->name + " ";
				break;
			case OutputType::AUDIO:
				text += "a" + output->name + " ";
				break;
			default:
				text += "s" + output->name + " ";
				break;
			}
		}
		return text;
	}
};

/// @brief How many steps the undo log holds once an empty arrangement instance is put on the kit as one.
int32_t with_an_undo_step(const FourTracks& song) {
	deluge::edits::Context ctx{*song.f.song, song.f.song->project};
	deluge::edits::AddInstance add{song.track(2), {.clip = std::nullopt, .pos = 0, .length = 96}};
	(void)deluge::edits::apply(
	    ctx, add,
	    deluge::edits::StepOpening{.type = ActionType::CLIP_INSTANCE_EDIT, .addition = ActionAddition::NOT_ALLOWED});
	return ss::undo_steps();
}

/// @brief Run the instrument load's job until nothing is in flight.
void run_out() {
	for (int32_t i = 0; i < 20000 && deluge::storage::load::instrumentLoad.inFlight(); ++i) {
		deluge::storage::load::instrumentLoad.routine();
	}
}

// The literals each edit leaves on the four tracks.
constexpr const char* kFour = "m5 m0 k1 s0 ";
constexpr const char* kMidiStepped = "m5 m1 k1 s0 ";
constexpr const char* kSynthToMidi = "m5 m0 k1 m1 ";
constexpr const char* kConverted = "m5 m0 k1 aAUDIO1 ";
constexpr const char* kFirstMovedUp = "m0 m5 k1 s0 ";
constexpr const char* kKitMovedDown = "m5 k1 m0 s0 ";
constexpr const char* kFirstDeleted = "m0 k1 s0 ";
constexpr const char* kNewAtEnd = "m5 m0 k1 s0 sBASS ";
constexpr const char* kNewAtStart = "sBASS m5 m0 k1 s0 ";
constexpr const char* kNewAtTwo = "m5 m0 sBASS k1 s0 ";

/// @brief The arrangement scrolled to @p y_scroll, as the vertical encoder leaves it.
void scroll_to(FourTracks& song, int32_t y_scroll) {
	song.f.song->persistentView.arrangementYScroll = y_scroll;
}

/// @return -1 for done, else the refusal's value.
int refusal_of(const std::expected<void, EditRefusal>& r) {
	return r ? -1 : static_cast<int>(r.error());
}

constexpr int kDone = -1;

/// @brief Counts the track-order changes a song's change feed delivers, by cause: a store no engine follower follows.
struct OrderChanges {
	int32_t writes{0};
	int32_t restores{0};
	void operator()(const deluge::project::Change& change) {
		++(change.cause() == deluge::project::Cause::Write ? writes : restores);
	}
};

/// @return The count of @p song's track-order changes, from zero. It outlives every song whose feed refers to it.
OrderChanges& order_changes_of(Song& song) {
	static OrderChanges changes;
	changes = {};
	song.live.feed.follow<deluge::project::TrackOrderRecord>(changes);
	return changes;
}

} // namespace

// clang-format off
describe arranger_track_edits("scenes/arranger TrackEdits' track members over the running app", $ {
	it("refuses a kit with a note becoming a synth, as the arranger does, and changes an empty synth to MIDI as an undo "
	   "step, the older step kept", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		expect(with_an_undo_step(song)).to_equal(1);
		deluge::ui::scenes::spec::PopupCapture refused_popups;
		expect(refusal_of(tracks.change_track_type(song.track(2), TrackKind::SYNTH)))
		    .to_equal(static_cast<int>(EditRefusal::NotEmpty));
		expect(refused_popups.seen_text()).to_equal(std::string{"popup: Clip not empty\n"});
		expect(song.order()).to_equal(std::string{kFour});
		expect(refusal_of(tracks.change_track_type(song.track(3), TrackKind::MIDI_OUT))).to_equal(kDone);
		expect(song.order()).to_equal(std::string{kSynthToMidi});
		expect(step_types()).to_equal(std::vector{ActionType::TRACK_EDIT, ActionType::CLIP_INSTANCE_EDIT});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(song.order()).to_equal(std::string{kFour});
	});

	it("refuses an audio track's type change, and a type change to audio", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		expect(refusal_of(tracks.change_track_type(song.track(1), TrackKind::AUDIO)))
		    .to_equal(static_cast<int>(EditRefusal::CantConvertType));
		expect(refusal_of(tracks.convert_track_to_audio(song.track(3)))).to_equal(kDone);
		expect(refusal_of(tracks.change_track_type(song.track(3), TrackKind::SYNTH)))
		    .to_equal(static_cast<int>(EditRefusal::CantConvertType));
		expect(song.order()).to_equal(std::string{kConverted});
	});

	it("steps a MIDI track's channel", _ {
		FourTracks song;
		deluge::gui::shell_host::track_edits().step_track_preset(song.track(1), 1);
		expect(song.order()).to_equal(std::string{kMidiStepped});
	});

	it("turns an empty synth into an audio track, and refuses a kit with a note or a track already audio", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		expect(refusal_of(tracks.convert_track_to_audio(song.track(2)))).to_equal(static_cast<int>(EditRefusal::NotEmpty));
		expect(refusal_of(tracks.convert_track_to_audio(song.track(3)))).to_equal(kDone);
		expect(song.order()).to_equal(std::string{kConverted});
		// The audio track keeps the converted track's place, and every track its row.
		expect(song.f.song->persistentView.arrangementYScroll).to_equal(0);
		expect(refusal_of(tracks.convert_track_to_audio(song.track(3))))
		    .to_equal(static_cast<int>(EditRefusal::NothingThere));
	});

	it("an arranger convert to audio of an empty synth with one clip is one step; undo gives the synth, its clip, its place and its state", _ {
		FourTracks song;
		Output* const synth = song.at(3);
		Clip* const clip = song.f.clip;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			synth->setColour(40);
			synth->mutedInArrangementMode = true;
			synth->seedDocOutputIdentity(); // the mute is the record's
		}
		const uint32_t id = synth->id().value_or(0);
		const std::string state = spec::track_state_digest(*song.f.song, id);
		const int32_t index = song.f.song->live.clips.session_clips.getIndexForClip(clip);
		expect(refusal_of(deluge::gui::shell_host::track_edits().convert_track_to_audio(song.track(3)))).to_equal(kDone);
		expect(song.order()).to_equal(std::string{kConverted});
		expect(step_types()).to_equal(std::vector{ActionType::TRACK_EDIT});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(song.order()).to_equal(std::string{kFour});
		expect(song.at(3)).to_equal(synth);
		expect(clip->output).to_equal(synth);
		expect(song.f.song->live.clips.session_clips.getIndexForClip(clip)).to_equal(index);
		expect(spec::track_state_digest(*song.f.song, id)).to_equal(state);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(song.order()).to_equal(std::string{kConverted});
	});

	it("a convert of a track an audio track records from: undo gives the recording source back", _ {
		FourTracks song;
		Output* const synth = song.at(3); // the empty synth, with its one clip
		AudioOutput* const sampler = song.f.song->createNewAudioOutput(nullptr, false);
		expect(sampler).not_().to_be_null();
		if (sampler == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*song.f.song, song.f.song->project};
		deluge::edits::CreateTrack create{deluge::edits::park_new_output(*song.f.song, *sampler), 4};
		expect(deluge::edits::apply(ctx, create, nullptr)).to_equal(Error::NONE);
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load}; // the song as given
			sampler->setInputChannel(AudioInputChannel::SPECIFIC_OUTPUT);
			sampler->setOutputRecordingFrom(synth);
		}
		expect(sampler->getOutputRecordingFrom()).to_equal(synth);
		actionLogger.deleteAllLogs();
		expect(refusal_of(deluge::gui::shell_host::track_edits().convert_track_to_audio(song.track(3)))).to_equal(kDone);
		Output* const converted = song.at(3);
		expect(converted->type).to_equal(OutputType::AUDIO);
		expect(sampler->getOutputRecordingFrom()).to_equal(converted);
		expect(step_types()).to_equal(std::vector{ActionType::TRACK_EDIT});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(song.at(3)).to_equal(synth);
		expect(sampler->getOutputRecordingFrom()).to_equal(synth);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(sampler->getOutputRecordingFrom()).to_equal(song.at(3));
		expect(song.at(3)->type).to_equal(OutputType::AUDIO);
	});

	it("keeps the row scroll and every track's row when a track in the lower half of the rows converts to audio", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		// The empty synth moved to the second place, on row 1 at the scroll of 0: below the shown rows' middle.
		const TrackId synth = song.track(3);
		expect(tracks.move_track(synth, -1)).to_equal(true);
		expect(tracks.move_track(synth, -1)).to_equal(true);
		expect(song.order()).to_equal(std::string{"m5 s0 m0 k1 "});
		expect(refusal_of(tracks.convert_track_to_audio(synth))).to_equal(kDone);
		expect(song.order()).to_equal(std::string{"m5 aAUDIO1 m0 k1 "});
		expect(song.f.song->persistentView.arrangementYScroll).to_equal(0);
	});

	it("moves a track up the song's order with +1 and down with -1, and not past either end", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		const TrackId first = song.track(0);
		expect(tracks.move_track(first, -1)).to_equal(false);
		expect(tracks.move_track(first, 1)).to_equal(true);
		expect(song.order()).to_equal(std::string{kFirstMovedUp});
		FourTracks again;
		expect(again.f.song->persistentView.arrangementYScroll).to_equal(0);
		expect(deluge::gui::shell_host::track_edits().move_track(again.track(2), -1)).to_equal(true);
		expect(again.order()).to_equal(std::string{kKitMovedDown});
		expect(deluge::gui::shell_host::track_edits().move_track(again.track(3), 1)).to_equal(false);
		// The move is the song's order alone: the arrangement's scroll is the vertical encoder's.
		expect(again.f.song->persistentView.arrangementYScroll).to_equal(0);
	});

	it("deletes a track with no clips in a step of its own, the older step kept, and refuses one with a session clip", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		expect(with_an_undo_step(song)).to_equal(1);
		expect(refusal_of(tracks.delete_track(song.track(3))))
		    .to_equal(static_cast<int>(EditRefusal::TrackHasSessionClips));
		expect(song.order()).to_equal(std::string{kFour});
		expect(ss::undo_steps()).to_equal(1);
		expect(refusal_of(tracks.delete_track(song.track(0)))).to_equal(kDone);
		expect(song.order()).to_equal(std::string{kFirstDeleted});
		expect(ss::undo_steps()).to_equal(2);
		expect(step_types().front()).to_equal(ActionType::TRACK_EDIT);
	});

	it("makes a synth at place 2 once its preset lands, and first and last as the arranger's empty rows do", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		expect(refusal_of(tracks.create_track(2))).to_equal(static_cast<int>(EditRefusal::Pending));
		expect(song.order()).to_equal(std::string{kFour});
		run_out();
		expect(song.order()).to_equal(std::string{kNewAtTwo});
		expect(step_types()).to_equal(std::vector{ActionType::TRACK_EDIT});
		FourTracks last;
		expect(refusal_of(deluge::gui::shell_host::track_edits().create_track(4)))
		    .to_equal(static_cast<int>(EditRefusal::Pending));
		run_out();
		expect(last.order()).to_equal(std::string{kNewAtEnd});
		FourTracks first;
		expect(refusal_of(deluge::gui::shell_host::track_edits().create_track(0)))
		    .to_equal(static_cast<int>(EditRefusal::Pending));
		run_out();
		expect(first.order()).to_equal(std::string{kNewAtStart});
		expect(refusal_of(deluge::gui::shell_host::track_edits().create_track(7)))
		    .to_equal(static_cast<int>(EditRefusal::NothingThere));
	});

	it("shows the error a new track's preset ran into, and adds no track", _ {
		// `ArrangerView::createNewInstrument`'s error arm: the error's popup, and the song as it was.
		FourTracks song;
		uitest::present_outcomes(); // what the examples before left
		deluge::ui::scenes::spec::PopupCapture popups;
		deluge::gui::shell_host::complete_new_track(
		    deluge::storage::PresetRequest{.track_place = 2},
		    deluge::storage::AcquireResult{.error = Error::FILE_CORRUPTED});
		uitest::present_outcomes();
		expect(popups.seen_text())
		    .to_equal("error: " + std::to_string(static_cast<int16_t>(Error::FILE_CORRUPTED)) + "\n");
		expect(song.order()).to_equal(std::string{kFour});
	});

	it("changes and steps a track scrolled off the arranger's screen", _ {
		FourTracks song;
		scroll_to(song, -kDisplayHeight);
		expect(refusal_of(deluge::gui::shell_host::track_edits().change_track_type(song.track(3), TrackKind::MIDI_OUT)))
		    .to_equal(kDone);
		expect(song.order()).to_equal(std::string{kSynthToMidi});
		FourTracks again;
		scroll_to(again, -kDisplayHeight);
		deluge::gui::shell_host::track_edits().step_track_preset(again.track(1), 1);
		expect(again.order()).to_equal(std::string{kMidiStepped});
	});

	it("points the knobs at the new type's or preset's clip, at nothing for a track with none, as main's type and "
	   "preset keys do", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		const auto owner = [] { return static_cast<int>(deluge::gui::shell_host::knob_focus().owner.index()); };
		constexpr int kNothing = 0; // std::monostate
		const auto on_the_kit = [&song, &owner] {
			deluge::gui::shell_host::focus_knobs_on(song.at(2)->getActiveClip());
			return owner();
		};
		// The MIDI track with no clip steps its channel: the knobs leave the kit for nothing.
		expect(on_the_kit()).not_().to_equal(kNothing);
		tracks.step_track_preset(song.track(0), 1);
		expect(owner()).to_equal(kNothing);
		// The synth with a clip becomes MIDI: the knobs go to that clip, now the MIDI track's.
		expect(on_the_kit()).not_().to_equal(kNothing);
		expect(refusal_of(tracks.change_track_type(song.track(3), TrackKind::MIDI_OUT))).to_equal(kDone);
		const auto* const midi = std::get_if<deluge::ui::controls::MidiFocus>(&deluge::gui::shell_host::knob_focus().owner);
		expect(midi).not_().to_be_null("the knobs on the MIDI track");
		if (midi != nullptr) {
			expect(midi->clip.has_value()).to_be_true("on its clip");
		}
		// A step landing with another view the root leaves the knobs to that view.
		setRootUILowLevel(&sessionView);
		const int kit_focus = on_the_kit();
		tracks.step_track_preset(song.track(0), 1);
		expect(owner()).to_equal(kit_focus);
		setRootUILowLevel(&arrangerView);
		deluge::gui::shell_host::release_knobs();
	});

	it("refuses a type change to audio before it looks at the kit's notes", _ {
		FourTracks song;
		expect(refusal_of(deluge::gui::shell_host::track_edits().change_track_type(song.track(2), TrackKind::AUDIO)))
		    .to_equal(static_cast<int>(EditRefusal::CantConvertType));
		expect(song.order()).to_equal(std::string{kFour});
	});

	it("refuses a move of more than one place, keeping the undo log", _ {
		FourTracks song;
		expect(with_an_undo_step(song)).to_equal(1);
		expect(deluge::gui::shell_host::track_edits().move_track(song.track(0), 2)).to_equal(false);
		expect(deluge::gui::shell_host::track_edits().move_track(song.track(1), 0)).to_equal(false);
		expect(song.order()).to_equal(std::string{kFour});
		expect(ss::undo_steps()).to_equal(1);
	});

	it("puts a new track at its place when the preset lands, after a scroll in between", _ {
		FourTracks song;
		expect(refusal_of(deluge::gui::shell_host::track_edits().create_track(4)))
		    .to_equal(static_cast<int>(EditRefusal::Pending));
		scroll_to(song, 2);
		run_out();
		expect(song.order()).to_equal(std::string{kNewAtEnd});
		expect(step_types()).to_equal(std::vector{ActionType::TRACK_EDIT});
		FourTracks first;
		scroll_to(first, -1);
		expect(refusal_of(deluge::gui::shell_host::track_edits().create_track(0)))
		    .to_equal(static_cast<int>(EditRefusal::Pending));
		scroll_to(first, -3);
		run_out();
		expect(first.order()).to_equal(std::string{kNewAtStart});
		// The first place scrolls the arrangement a row, so the tracks already there stay still.
		expect(first.f.song->persistentView.arrangementYScroll).to_equal(-2);
	});
});

describe arranger_track_edits_by_id("scenes/arranger the track edits, by id, with no arranger row held", $ {
	deluge::ui::scenes::spec::write_load_presets();

	it("creates a synth at a place once its preset lands, pressing nothing", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		const auto r = deluge::gui::shell_host::track_edits().create_track(6);
		expect(refusal_of(r)).to_equal(static_cast<int>(EditRefusal::Pending));
		ar::settle_loads();
		expect(currentSong->getNumOutputs()).to_equal(7);
		expect(static_cast<int>(deluge::gui::shell_host::arrangement_rows().tracks()[6].kind))
		    .to_equal(static_cast<int>(TrackKind::SYNTH));
		expect(static_cast<uint32_t>(currentUIMode)).to_equal(uint32_t{UI_MODE_NONE});
	});

	it("moves a track up the song's order with +1, keeping the history: the move a step above the older one", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		setRootUILowLevel(&arrangerView);
		const auto kit = ar::track(1);
		const auto made = deluge::gui::shell_host::arrangement_edits().add_instance(
		    deluge::ui::scenes::bind::InstancePlace{.track = ar::track(0), .pos = 6 * ar::bar()}, ar::session_clip(0),
		    ar::bar());
		expect(made.has_value()).to_equal(true);
		expect(ar::undo_depth()).to_equal(1);
		const Action* const older = actionLogger.firstAction[BEFORE];
		expect(deluge::gui::shell_host::track_edits().move_track(kit, 1)).to_equal(true);
		expect(std::to_underlying(ar::track(2))).to_equal(std::to_underlying(kit));
		expect(ar::undo_depth()).to_equal(2);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		if (actionLogger.firstAction[BEFORE] == nullptr || actionLogger.firstAction[BEFORE]->nextAction == nullptr) {
			return;
		}
		expect(actionLogger.firstAction[BEFORE]->type).to_equal(ActionType::TRACK_EDIT);
		expect(actionLogger.firstAction[BEFORE]->nextAction).to_equal(older);
		nullifyUIs();
	});

	it("breaks the history of a held track's move while the arrangement records, the track still moved", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		setRootUILowLevel(&arrangerView);
		const auto kit = ar::track(1);
		const RecordingMode outer = playbackHandler.recording;
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		const bool moved = deluge::gui::shell_host::track_edits().move_track(kit, 1);
		deluge::gui::shell_host::track_edits().end_track_moves(kit);
		playbackHandler.recording = outer;
		expect(moved).to_equal(true);
		expect(std::to_underlying(ar::track(2))).to_equal(std::to_underlying(kit));
		expect(ar::undo_depth()).to_equal(0);
		expect(actionLogger.history_broken()).to_be_true();
		nullifyUIs();
	});

});
describe arranger_track_feed("scenes/arranger a track move through the song's change feed", $ {
	it("delivers a move's undo to the feed once, and its redo once", _ {
		FourTracks song;
		const OrderChanges& changes = order_changes_of(*song.f.song);
		expect(deluge::gui::shell_host::track_edits().move_track(song.track(0), 1)).to_equal(true);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(changes.restores).to_equal(1);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(changes.restores).to_equal(2);
	});

	it("delivers a move to the feed once, as a write", _ {
		FourTracks song;
		const OrderChanges& changes = order_changes_of(*song.f.song);
		expect(deluge::gui::shell_host::track_edits().move_track(song.track(0), 1)).to_equal(true);
		expect(changes.writes).to_equal(1);
	});

	it("delivers a refused move nothing", _ {
		FourTracks song;
		const OrderChanges& changes = order_changes_of(*song.f.song);
		expect(deluge::gui::shell_host::track_edits().move_track(song.track(0), -1)).to_equal(false);
		expect(changes.writes).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(arranger_track_edits_spec, arranger_track_edits, arranger_track_edits_by_id, arranger_track_feed)
