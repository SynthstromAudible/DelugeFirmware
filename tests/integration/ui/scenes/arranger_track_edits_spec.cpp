/// @file
/// @brief `TrackEdits`' track-addressed members over the running app, on a song of four tracks: a type change, a
///        preset step, a conversion to audio, a move, a deletion and a new track. The legacy arranger's own gestures
///        are driven alike, and both answer the literals below, which the base's arranger (before its arms called the
///        host) answers too. On `tests/fixtures/card-preset-load.card`.

#include "board_config.h"
#include "gui/ui/load/instrument_load.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "hid/button.h"
#include "model/action/action_logger.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/instance_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/output.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "storage/storage_manager.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/track_edits.h"

#include "support/arranger_rig.h"
#include "support/preset_card.h"
#include "support/session_song.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

#include <cstdint>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <utility>

#include "support/spec_main.h"

/// Legacy's held-button state, which `Buttons::isButtonPressed` reads.
namespace Buttons {
extern bool buttonStates[NUM_BUTTON_COLS + 1][NUM_BUTTON_ROWS];
} // namespace Buttons

namespace bind = deluge::ui::scenes::bind;
namespace spec = deluge::ui::scenes::spec;
namespace ss = deluge::ui::test::session;
namespace ar = deluge::ui::test::arranger;
using deluge::project::TrackId;
using deluge::project::TrackKind;
using deluge::ui::scenes::bind::EditRefusal;

namespace {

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
		if (const auto i = row.notes.insertSorted(0)) {
			row.notes[*i].setLength(24);
			row.notes[*i].setVelocity(64);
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
		setRootUILowLevel(&arrangerView);
		currentUIMode = UI_MODE_NONE;
		arrangerView.repopulateOutputsOnScreen(false);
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
	for (int32_t i = 0; i < 20000 && deluge::gui::instrumentLoad.inFlight(); ++i) {
		deluge::gui::instrumentLoad.routine();
	}
}

/// @brief Hold or release @p button on legacy's side, as `Buttons::isButtonPressed` reads it.
void legacy_hold(deluge::hid::Button button, bool on) {
	const auto xy = deluge::hid::button::toXY(button);
	::Buttons::buttonStates[xy.x][xy.y] = on;
}

/// @brief The arranger's audition pad on row @p y pressed: its track held, or a new track's acquisition begun.
void press_audition(int32_t y) {
	(void)arrangerView.handleAuditionPadAction(y, 1, &arrangerView);
}
void release_audition(int32_t y) {
	(void)arrangerView.handleAuditionPadAction(y, 0, &arrangerView);
}

/// @brief @p button pressed and released on the arranger while row @p y's audition pad is held.
void button_on_held(int32_t y, deluge::hid::Button button) {
	press_audition(y);
	(void)arrangerView.buttonAction(button, true);
	(void)arrangerView.buttonAction(button, false);
	release_audition(y);
}

// The literals each edit leaves on the four tracks.
constexpr const char* kFour = "m5 m0 k1 s0 ";
constexpr const char* kMidiStepped = "m5 m1 k1 s0 ";
constexpr const char* kSynthToMidi = "m5 m0 k1 m1 ";
constexpr const char* kConverted = "aAUDIO1 m5 m0 k1 ";
constexpr const char* kFirstMovedUp = "m0 m5 k1 s0 ";
constexpr const char* kKitMovedDown = "m5 k1 m0 s0 ";
constexpr const char* kFirstDeleted = "m0 k1 s0 ";
constexpr const char* kNewAtEnd = "m5 m0 k1 s0 sBASS ";
constexpr const char* kNewAtStart = "sBASS m5 m0 k1 s0 ";
constexpr const char* kNewAtTwo = "m5 m0 sBASS k1 s0 ";

/// @brief The arrangement scrolled to @p y_scroll, its rows refilled, as the vertical encoder leaves them.
void scroll_to(FourTracks& song, int32_t y_scroll) {
	song.f.song->persistentView.arrangementYScroll = y_scroll;
	arrangerView.repopulateOutputsOnScreen(false);
}

/// @return How many of the arranger's screen rows show a track.
int32_t rows_showing() {
	int32_t n = 0;
	for (const Output* output : arrangerView.outputsOnScreen) {
		n += output != nullptr ? 1 : 0;
	}
	return n;
}

/// @return -1 for done, else the refusal's value.
int refusal_of(const std::expected<void, EditRefusal>& r) {
	return r ? -1 : static_cast<int>(r.error());
}

constexpr int kDone = -1;

} // namespace

// clang-format off
describe arranger_track_gestures("scenes/arranger the legacy arranger's track gestures on four tracks", $ {
	it("refuses SYNTH on a held kit with a note, and changes an empty synth to MIDI", _ {
		FourTracks song;
		button_on_held(2, deluge::hid::button::SYNTH);
		expect(song.order()).to_equal(std::string{kFour});
		button_on_held(3, deluge::hid::button::MIDI);
		expect(song.order()).to_equal(std::string{kSynthToMidi});
	});

	it("steps a held MIDI track's channel with SELECT", _ {
		FourTracks song;
		press_audition(1);
		arrangerView.selectEncoderAction(1);
		release_audition(1);
		expect(song.order()).to_equal(std::string{kMidiStepped});
	});

	it("turns a held empty synth into an audio track with SELECT pressed", _ {
		FourTracks song;
		button_on_held(3, deluge::hid::button::SELECT_ENC);
		expect(song.order()).to_equal(std::string{kConverted});
	});

	it("moves a held track up the song's order with the vertical encoder, and the kit down", _ {
		FourTracks song;
		press_audition(0);
		(void)arrangerView.verticalEncoderAction(1);
		release_audition(0);
		expect(song.order()).to_equal(std::string{kFirstMovedUp});
		FourTracks again;
		press_audition(2);
		(void)arrangerView.verticalEncoderAction(-1);
		release_audition(2);
		expect(again.order()).to_equal(std::string{kKitMovedDown});
	});

	it("deletes a held track with no clips, wiping the undo log, and refuses one with a session clip", _ {
		FourTracks song;
		expect(with_an_undo_step(song)).to_equal(1);
		button_on_held(3, deluge::hid::button::SAVE);
		expect(song.order()).to_equal(std::string{kFour});
		expect(ss::undo_steps()).to_equal(1);
		button_on_held(0, deluge::hid::button::SAVE);
		expect(song.order()).to_equal(std::string{kFirstDeleted});
		expect(ss::undo_steps()).to_equal(0);
	});

	it("makes a synth on the empty row above the tracks, and on the row below them", _ {
		FourTracks song;
		press_audition(4);
		release_audition(4);
		run_out();
		expect(song.order()).to_equal(std::string{kNewAtEnd});
		FourTracks again;
		again.f.song->persistentView.arrangementYScroll = -1;
		arrangerView.repopulateOutputsOnScreen(false);
		press_audition(0);
		release_audition(0);
		run_out();
		expect(again.order()).to_equal(std::string{kNewAtStart});
	});
});

describe arranger_track_edits("scenes/arranger TrackEdits' track members over the running app", $ {
	it("refuses a kit with a note becoming a synth, as the arranger does, and changes an empty synth to MIDI", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		expect(refusal_of(tracks.change_track_type(song.track(2), TrackKind::SYNTH)))
		    .to_equal(static_cast<int>(EditRefusal::NotEmpty));
		expect(song.order()).to_equal(std::string{kFour});
		expect(refusal_of(tracks.change_track_type(song.track(3), TrackKind::MIDI_OUT))).to_equal(kDone);
		expect(song.order()).to_equal(std::string{kSynthToMidi});
	});

	it("refuses an audio track's type change, and a type change to audio", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		expect(refusal_of(tracks.change_track_type(song.track(1), TrackKind::AUDIO)))
		    .to_equal(static_cast<int>(EditRefusal::CantConvertType));
		expect(refusal_of(tracks.convert_track_to_audio(song.track(3)))).to_equal(kDone);
		expect(refusal_of(tracks.change_track_type(song.track(0), TrackKind::SYNTH)))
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
		expect(refusal_of(tracks.convert_track_to_audio(song.track(0))))
		    .to_equal(static_cast<int>(EditRefusal::NothingThere));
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

	it("deletes a track with no clips, wiping the undo log, and refuses one with a session clip", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		expect(with_an_undo_step(song)).to_equal(1);
		expect(refusal_of(tracks.delete_track(song.track(3))))
		    .to_equal(static_cast<int>(EditRefusal::InstrumentHasClips));
		expect(song.order()).to_equal(std::string{kFour});
		expect(ss::undo_steps()).to_equal(1);
		expect(refusal_of(tracks.delete_track(song.track(0)))).to_equal(kDone);
		expect(song.order()).to_equal(std::string{kFirstDeleted});
		expect(ss::undo_steps()).to_equal(0);
	});

	it("makes a synth at place 2 once its preset lands, and first and last as the arranger's empty rows do", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		expect(refusal_of(tracks.create_track(2))).to_equal(static_cast<int>(EditRefusal::Pending));
		expect(song.order()).to_equal(std::string{kFour});
		run_out();
		expect(song.order()).to_equal(std::string{kNewAtTwo});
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

	it("changes and steps a track scrolled off the arranger's screen, writing no row", _ {
		FourTracks song;
		scroll_to(song, -kDisplayHeight);
		expect(rows_showing()).to_equal(0);
		expect(refusal_of(deluge::gui::shell_host::track_edits().change_track_type(song.track(3), TrackKind::MIDI_OUT)))
		    .to_equal(kDone);
		expect(song.order()).to_equal(std::string{kSynthToMidi});
		expect(rows_showing()).to_equal(0);
		FourTracks again;
		scroll_to(again, -kDisplayHeight);
		deluge::gui::shell_host::track_edits().step_track_preset(again.track(1), 1);
		expect(again.order()).to_equal(std::string{kMidiStepped});
		expect(rows_showing()).to_equal(0);
	});

	it("leaves the row the user holds held, and its track on it, through another track's change and step", _ {
		FourTracks song;
		bind::TrackEdits& tracks = deluge::gui::shell_host::track_edits();
		press_audition(0);
		expect(refusal_of(tracks.change_track_type(song.track(3), TrackKind::MIDI_OUT))).to_equal(kDone);
		expect(song.order()).to_equal(std::string{kSynthToMidi});
		expect(currentUIMode).to_equal(uint32_t{UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION});
		expect(static_cast<int32_t>(arrangerView.yPressedEffective)).to_equal(0);
		expect(arrangerView.outputsOnScreen[0]).to_equal(song.at(0));
		expect(arrangerView.outputsOnScreen[3]).to_equal(song.at(3));
		// A synth's preset lands later: the held row and its track are still the user's when it does.
		expect(refusal_of(tracks.change_track_type(song.track(1), TrackKind::SYNTH)))
		    .to_equal(static_cast<int>(EditRefusal::Pending));
		run_out();
		expect(static_cast<int>(song.at(1)->type)).to_equal(static_cast<int>(OutputType::SYNTH));
		expect(arrangerView.outputsOnScreen[1]).to_equal(song.at(1));
		expect(static_cast<int32_t>(arrangerView.yPressedEffective)).to_equal(0);
		expect(arrangerView.outputsOnScreen[0]).to_equal(song.at(0));
		release_audition(0);
		FourTracks again;
		press_audition(0);
		deluge::gui::shell_host::track_edits().step_track_preset(again.track(1), 1);
		expect(again.order()).to_equal(std::string{kMidiStepped});
		expect(static_cast<int32_t>(arrangerView.yPressedEffective)).to_equal(0);
		expect(arrangerView.outputsOnScreen[0]).to_equal(again.at(0));
		release_audition(0);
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

	it("draws a new track on the row its place has when the preset lands, after a scroll in between", _ {
		FourTracks song;
		expect(refusal_of(deluge::gui::shell_host::track_edits().create_track(4)))
		    .to_equal(static_cast<int>(EditRefusal::Pending));
		scroll_to(song, 2);
		run_out();
		expect(song.order()).to_equal(std::string{kNewAtEnd});
		expect(arrangerView.outputsOnScreen[2]).to_equal(song.at(4));
		expect(arrangerView.outputsOnScreen[4]).to_be_null();
		FourTracks first;
		scroll_to(first, -1);
		expect(refusal_of(deluge::gui::shell_host::track_edits().create_track(0)))
		    .to_equal(static_cast<int>(EditRefusal::Pending));
		scroll_to(first, -3);
		run_out();
		expect(first.order()).to_equal(std::string{kNewAtStart});
		expect(first.f.song->persistentView.arrangementYScroll).to_equal(-2);
		expect(arrangerView.outputsOnScreen[1]).to_be_null();
		expect(arrangerView.outputsOnScreen[2]).to_equal(first.at(0));
		expect(arrangerView.outputsOnScreen[3]).to_equal(first.at(1));
	});
});

describe arranger_track_edits_by_id("scenes/arranger the track edits, by id, with no arranger row held", $ {
	deluge::ui::scenes::spec::write_load_presets();

	it("creates a synth at a place once its preset lands, pressing nothing", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		arrangerView.yPressedEffective = 0; // legacy's press fields are not what the host reads
		const auto r = deluge::gui::shell_host::track_edits().create_track(6);
		expect(refusal_of(r)).to_equal(static_cast<int>(EditRefusal::Pending));
		ar::settle_loads();
		expect(currentSong->getNumOutputs()).to_equal(7);
		expect(static_cast<int>(deluge::gui::shell_host::arrangement_rows().tracks()[6].kind))
		    .to_equal(static_cast<int>(TrackKind::SYNTH));
		expect(currentUIMode).to_equal(uint32_t{UI_MODE_NONE});
	});

	it("moves a track up the song's order with +1, and wipes the history as main does", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		setRootUILowLevel(&arrangerView);
		const auto kit = ar::track(1);
		const auto made = deluge::gui::shell_host::arrangement_edits().add_instance(
		    deluge::ui::scenes::bind::InstancePlace{.track = ar::track(0), .pos = 6 * ar::bar()}, ar::session_clip(0),
		    ar::bar());
		expect(made.has_value()).to_equal(true);
		expect(ar::undo_depth()).to_equal(1);
		expect(deluge::gui::shell_host::track_edits().move_track(kit, 1)).to_equal(true);
		expect(std::to_underlying(ar::track(2))).to_equal(std::to_underlying(kit));
		expect(ar::undo_depth()).to_equal(0);
		nullifyUIs();
	});

	it("lands a type change after its pad is let go: the track changes and nothing holds or auditions it", _ {
		FourTracks song;
		press_audition(3);
		expect(refusal_of(deluge::gui::shell_host::track_edits().change_track_type(song.track(3), TrackKind::KIT)))
		    .to_equal(static_cast<int>(EditRefusal::Pending));
		release_audition(3);
		expect(currentUIMode).to_equal(uint32_t{UI_MODE_NONE});
		run_out();
		expect(static_cast<int>(song.at(3)->type)).to_equal(static_cast<int>(OutputType::KIT));
		expect(arrangerView.outputsOnScreen[3]).to_equal(song.at(3));
		expect(currentUIMode).to_equal(uint32_t{UI_MODE_NONE});
	});

	it("lands a type change under the press still holding its row: the press holds the new track", _ {
		FourTracks song;
		press_audition(3);
		expect(refusal_of(deluge::gui::shell_host::track_edits().change_track_type(song.track(3), TrackKind::KIT)))
		    .to_equal(static_cast<int>(EditRefusal::Pending));
		run_out();
		expect(static_cast<int>(song.at(3)->type)).to_equal(static_cast<int>(OutputType::KIT));
		expect(currentUIMode).to_equal(uint32_t{UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION});
		expect(arrangerView.outputsOnScreen[3]).to_equal(song.at(3));
		release_audition(3);
		expect(currentUIMode).to_equal(uint32_t{UI_MODE_NONE});
	});
});
// clang-format on

DELUGE_SPEC(arranger_track_edits_spec, arranger_track_gestures, arranger_track_edits, arranger_track_edits_by_id)
