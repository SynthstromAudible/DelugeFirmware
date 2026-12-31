/// @file
/// @brief The arrangement's ports over the running app: `ArrangementRows` reads the song's tracks, instances, play
///        position and navigation; `ArrangementScroll` writes the navigation and follow mode; the `LaunchActions`
///        track members mute, solo and arm as the arranger's status pad does: the literals below are what the base's
///        arranger's status pad left (before it called the host).

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_instances.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "ports/arrangement_rows.h"
#include "ports/arrangement_scroll.h"
#include "ports/launch_actions.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "support/held_gestures.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"

#include "support/arranger_rig.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include "ui/scenes/bind/ports/launch_actions.h"

#include "definitions_cxx.hpp"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/launch_actions.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ar = deluge::ui::test::arranger;
namespace bind = deluge::ui::scenes::bind;
namespace spec = deluge::ui::scenes::spec;
namespace ports = deluge::ports;
using deluge::project::ClipId;
using deluge::project::InstanceId;
using deluge::project::TrackId;

namespace {

/// @brief A song of five synth tracks, the first with three instances a loop apart: its session clip at 0, an empty
///        instance at two loops and an arrangement-only clip at four, each a loop long.
struct ArrangedSong {
	spec::SongFixture f;
	std::vector<Output*> outputs; ///< the song's tracks, in its order
	Clip* white = nullptr;        ///< the arrangement-only clip
	int32_t loop = 0;             ///< the session clip's loop length
	InstanceId session_instance{}, empty_instance{}, white_instance{};

	ArrangedSong() : f{spec::make_synth_song()} {
		for (const char* name : {"1", "2", "3", "4"}) {
			(void)spec::add_session_synth(f, name);
		}
		for (Output* output = f.song->live.media.first_output; output != nullptr; output = output->next) {
			outputs.push_back(output);
		}
		// Each track's clip active on it, as a loaded song's are.
		for (Clip* clip : f.song->live.clips.session_clips) {
			if (clip->output->getActiveClip() == nullptr) {
				alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
				(void)clip->output->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, clip),
				                                  PgmChangeSend::NEVER);
			}
		}
		loop = f.clip->loopLength();
		deluge::edits::Context ctx{*f.song, f.song->project};
		const TrackId track = track_of(*f.clip->output);
		deluge::edits::AddInstance session{track, {.clip = ClipId{f.clip->id()}, .pos = 0, .length = loop}};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(void)session.apply(ctx);
		}
		session_instance = session.added().value_or(InstanceId{0});
		deluge::edits::AddInstance empty{track, {.clip = std::nullopt, .pos = 2 * loop, .length = loop}};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(void)empty.apply(ctx);
		}
		empty_instance = empty.added().value_or(InstanceId{0});
		// A clone of the clip, placed at four loops, then out of the session: arrangement-only.
		const auto clips_before = static_cast<int32_t>(std::ssize(f.song->live.clips.session_clips));
		deluge::edits::AddClip clone{track, deluge::model::ClipList::SESSION, clips_before, ClipId{f.clip->id()}};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(void)clone.apply(ctx);
		}
		white = f.song->live.clips.session_clips[clips_before];
		deluge::edits::AddInstance placed{track, {.clip = ClipId{white->id()}, .pos = 4 * loop, .length = loop}};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(void)placed.apply(ctx);
		}
		white_instance = placed.added().value_or(InstanceId{0});
		deluge::edits::RemoveClip remove{ClipId{white->id()},
		                                 static_cast<int32_t>(f.song->live.clips.arrangement_only_clips.size())};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(void)remove.apply(ctx);
		}
		f.song->persistentView.arrangementYScroll = 0;
		deluge::ui::scenes::spec::stage({});
	}

	[[nodiscard]] static TrackId track_of(const Output& output) { return TrackId{output.id().value_or(0)}; }
	[[nodiscard]] TrackId track(std::size_t i) const { return track_of(*outputs[i]); }

	/// @brief Each track's arrangement mute and solo, `m`/`s` or `-` each, then whether any solos.
	[[nodiscard]] std::string mute_solo() const {
		std::string text;
		for (const Output* output : outputs) {
			text += output->mutedInArrangementMode ? 'm' : '-';
			text += output->soloingInArrangementMode ? 's' : '-';
			text += ' ';
		}
		return text + (f.song->getAnyOutputsSoloingInArrangement() ? "any" : "none");
	}
};

/// @brief The arrangement playing at @p pos on the internal clock for the scope, its first tick not yet scheduled, so
///        the live position is the last processed one; everything put back on scope exit.
struct ArrangementPlaying {
	PlaybackMode* mode = currentPlaybackMode;
	uint8_t state = playbackHandler.playbackState;
	int64_t scheduled = playbackHandler.nextTimerTickScheduled;
	int64_t actioned = playbackHandler.lastSwungTickActioned;
	int32_t processed = arrangement.lastProcessedPos;

	explicit ArrangementPlaying(int32_t pos) {
		currentPlaybackMode = &arrangement;
		playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		playbackHandler.nextTimerTickScheduled = 0;
		playbackHandler.lastSwungTickActioned = 0;
		arrangement.lastProcessedPos = pos;
	}
	ArrangementPlaying(const ArrangementPlaying&) = delete;
	ArrangementPlaying& operator=(const ArrangementPlaying&) = delete;
	~ArrangementPlaying() {
		currentPlaybackMode = mode;
		playbackHandler.playbackState = state;
		playbackHandler.nextTimerTickScheduled = scheduled;
		playbackHandler.lastSwungTickActioned = actioned;
		arrangement.lastProcessedPos = processed;
	}
};

// The literals each status-pad sequence leaves, on five tracks with the song stopped.
constexpr const char* kAfterMute = "-- m- -- -- -- none";
constexpr const char* kAfterUnmute = "-- -- -- -- -- none";
constexpr const char* kAfterSolo1 = "-- -s -- -- -- any";
constexpr const char* kAfterSolo3 = "-- -s -- -s -- any";
constexpr const char* kAfterMuteSoloing1 = "-- -- -- -s -- any";
constexpr const char* kAfterUnsolo3 = "-- -- -- -- -- none";
constexpr const char* kMutedThenSoloed = "m- -s -- -- -- any";

} // namespace

// clang-format off
describe arrangement_launch_actions("scenes/arranger LaunchActions' track members over the running app", $ {
	it("mutes as the arranger's status pad mutes", _ {
		ArrangedSong song;
		bind::LaunchActions& launch = ports::launch_actions();
		launch.mute_in_arrangement(song.track(1));
		expect(song.mute_solo()).to_equal(std::string{kAfterMute});
		launch.mute_in_arrangement(song.track(1));
		expect(song.mute_solo()).to_equal(std::string{kAfterUnmute});
	});

	it("solos and unsolos as the arranger's status pad does", _ {
		ArrangedSong song;
		bind::LaunchActions& launch = ports::launch_actions();
		launch.solo_in_arrangement(song.track(1));
		expect(song.mute_solo()).to_equal(std::string{kAfterSolo1});
		launch.solo_in_arrangement(song.track(3));
		expect(song.mute_solo()).to_equal(std::string{kAfterSolo3});
		launch.mute_in_arrangement(song.track(1));
		expect(song.mute_solo()).to_equal(std::string{kAfterMuteSoloing1});
		launch.solo_in_arrangement(song.track(3));
		expect(song.mute_solo()).to_equal(std::string{kAfterUnsolo3});
		launch.mute_in_arrangement(song.track(0));
		launch.solo_in_arrangement(song.track(1));
		expect(song.mute_solo()).to_equal(std::string{kMutedThenSoloed});
	});

	it("toggles a track's record arm", _ {
		ArrangedSong song;
		ports::launch_actions().arm_track(song.track(2));
		expect(song.outputs[2]->armedForRecording).to_be_true();
		ports::launch_actions().arm_track(song.track(2));
		expect(song.outputs[2]->armedForRecording).to_be_false();
	});

	it("tells the arranger's status pad whether every row redraws: when the soloing begins or ends", _ {
		ArrangedSong song;
		expect(ports::solo_track_in_arrangement(song.track(1))).to_be_true();
		expect(ports::solo_track_in_arrangement(song.track(3))).to_be_false();
		expect(ports::mute_track_in_arrangement(song.track(1))).to_be_false();
		expect(ports::mute_track_in_arrangement(song.track(3))).to_be_true();
		expect(ports::mute_track_in_arrangement(song.track(2))).to_be_false();
	});
});

describe arrangement_rows("scenes/arranger ArrangementRows and ArrangementScroll over the running app", $ {
	it("lists the song's tracks in order with their arrangement flags and names", _ {
		ArrangedSong song;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			song.outputs[1]->setMutedInArrangement(true);
			song.outputs[2]->setSoloingInArrangement(true);
			song.outputs[3]->setArmedForRecording(true);
		}
		const std::vector<bind::ArrangementTrack> tracks = ports::arrangement_rows().tracks();
		expect(tracks.size()).to_equal(std::size_t{5});
		if (tracks.size() != 5) {
			return;
		}
		for (std::size_t i = 0; i < 5; ++i) {
			expect(tracks[i].track).to_equal(song.track(i));
			expect(tracks[i].kind).to_equal(deluge::project::TrackKind::SYNTH);
			expect(tracks[i].name).to_equal(std::string{song.outputs[i]->name.c_str()});
			expect(tracks[i].muted).to_equal(i == 1);
			expect(tracks[i].soloing).to_equal(i == 2);
			expect(tracks[i].armed_for_recording).to_equal(i == 3);
			expect(tracks[i].wants_arrangement_record).to_equal(i == 3);
			expect(tracks[i].recording).to_be_false();
			expect(tracks[i].input_learned).to_be_false();
		}
	});

	it("answers a track's status alone as its listing does, and none for a track the song does not hold", _ {
		ArrangedSong song;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			song.outputs[1]->setMutedInArrangement(true);
			song.outputs[2]->setSoloingInArrangement(true);
		}
		song.outputs[3]->recordingInArrangement = true;
		for (std::size_t i = 0; i < 5; ++i) {
			const std::optional<bind::ArrangementTrackStatus> status =
			    ports::arrangement_rows().track_status(song.track(i));
			const auto text = [](bool muted, bool soloing, bool recording) {
				return std::format("muted {} soloing {} recording {}", muted, soloing, recording);
			};
			expect(status ? text(status->muted, status->soloing, status->recording) : std::string{"none"})
			    .to_equal(text(i == 1, i == 2, i == 3));
		}
		song.outputs[3]->recordingInArrangement = false;
		expect(ports::arrangement_rows().track_status(deluge::project::TrackId{0xFFFF}).has_value()).to_equal(false);
	});

	it("lists a track's instances as the model holds them, each with its clip's kind, section and loop", _ {
		ArrangedSong song;
		const TrackId track = ArrangedSong::track_of(*song.f.clip->output);
		const std::vector<bind::ArrangementInstance> got =
		    ports::arrangement_rows().instances(track, 0, 8 * song.loop);
		const deluge::model::InstanceList model = deluge::model::instances_of(*song.f.song, *song.f.clip->output);
		expect(got.size()).to_equal(std::size_t{3});
		expect(static_cast<std::size_t>(model.size())).to_equal(got.size());
		if (got.size() != 3 || model.size() != 3) {
			return;
		}
		for (int32_t i = 0; i < 3; ++i) {
			expect(got[i].instance).to_equal(model[i].id);
			expect(got[i].pos).to_equal(model[i].pos);
			expect(got[i].length).to_equal(model[i].length);
			expect(got[i].recording).to_be_false();
		}
		expect(got[0].instance).to_equal(song.session_instance);
		expect(got[0].clip).to_equal(std::optional{ClipId{song.f.clip->id()}});
		expect(got[0].clip_kind).to_equal(bind::InstanceClip::SESSION);
		expect(got[0].pos).to_equal(0);
		expect(got[0].clip_length).to_equal(song.loop);
		expect(static_cast<int32_t>(got[0].section)).to_equal(static_cast<int32_t>(song.f.clip->section()));
		expect(got[0].audio).to_be_false();
		expect(got[1].instance).to_equal(song.empty_instance);
		expect(got[1].clip.has_value()).to_be_false();
		expect(got[1].clip_kind).to_equal(bind::InstanceClip::EMPTY);
		expect(got[1].pos).to_equal(2 * song.loop);
		expect(got[1].clip_length).to_equal(0);
		expect(got[2].instance).to_equal(song.white_instance);
		expect(got[2].clip).to_equal(std::optional{ClipId{song.white->id()}});
		expect(got[2].clip_kind).to_equal(bind::InstanceClip::ARRANGEMENT_ONLY);
		expect(got[2].pos).to_equal(4 * song.loop);
	});

	it("lists only the instances overlapping the range, and none for a track with none", _ {
		ArrangedSong song;
		const TrackId track = ArrangedSong::track_of(*song.f.clip->output);
		const auto mid = ports::arrangement_rows().instances(track, 2 * song.loop, 3 * song.loop);
		expect(mid.size()).to_equal(std::size_t{1});
		if (!mid.empty()) {
			expect(mid[0].instance).to_equal(song.empty_instance);
		}
		expect(ports::arrangement_rows().instances(track, song.loop, 2 * song.loop).empty()).to_be_true();
		const TrackId other = song.track(song.outputs[0] == song.f.clip->output ? 1 : 0);
		expect(ports::arrangement_rows().instances(other, 0, 8 * song.loop).empty()).to_be_true();
	});

	it("marks recording only the instance whose clip records linearly into the arrangement", _ {
		ArrangedSong song;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song.f.song, song.f.clip);
		(void)song.f.clip->beginLinearRecording(stack, 0);
		const TrackId track = ArrangedSong::track_of(*song.f.clip->output);
		auto got = ports::arrangement_rows().instances(track, 0, 8 * song.loop);
		expect(got.size()).to_equal(std::size_t{3});
		if (got.size() == 3) {
			expect(got[0].recording).to_be_false(); // the track does not record into the arrangement
		}
		song.f.clip->output->recordingInArrangement = true;
		got = ports::arrangement_rows().instances(track, 0, 8 * song.loop);
		expect(got.size()).to_equal(std::size_t{3});
		if (got.size() == 3) {
			expect(got[0].recording).to_be_true();
			expect(got[1].recording).to_be_false();
			expect(got[2].recording).to_be_false();
		}
		song.f.clip->output->recordingInArrangement = false;
	});

	it("lists a recording instance while its live end reaches a range past its own end, beyond both ends", _ {
		ArrangedSong song;
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song.f.song, song.f.clip);
		(void)song.f.clip->beginLinearRecording(stack, 0);
		song.f.clip->output->recordingInArrangement = true;
		const TrackId track = ArrangedSong::track_of(*song.f.clip->output);
		// The session instance is [0, loop); the range [1.25, 1.75) loops lies past its end and before the empty one.
		const int32_t from = song.loop + song.loop / 4;
		const int32_t to = song.loop + 3 * song.loop / 4;
		expect(ports::arrangement_rows().instances(track, from, to).empty()).to_be_true(); // stopped
		{
			const ArrangementPlaying playing{2 * song.loop}; // the live end past both from and to
			const auto got = ports::arrangement_rows().instances(track, from, to);
			expect(got.size()).to_equal(std::size_t{1});
			if (!got.empty()) {
				expect(got[0].instance).to_equal(song.session_instance);
				expect(got[0].recording).to_be_true();
				expect(got[0].length).to_equal(song.loop); // its own length; only the range test reaches further
			}
		}
		{
			const ArrangementPlaying playing{from}; // the live end at from: not past it
			expect(ports::arrangement_rows().instances(track, from, to).empty()).to_be_true();
		}
		song.f.clip->output->recordingInArrangement = false;
	});

	it("round-trips the navigation, and the follow mode is the song's", _ {
		ArrangedSong song;
		bind::ArrangementScroll& scroll = ports::arrangement_scroll();
		const bind::ArrangementNavigation nav{.x_scroll = 4 * song.loop, .x_zoom = 96, .y_scroll = 1};
		scroll.set_navigation(nav);
		expect(ports::arrangement_rows().navigation()).to_equal(nav);
		expect(song.f.song->persistentView.xScroll[NAVIGATION_ARRANGEMENT]).to_equal(4 * song.loop);
		expect(song.f.song->persistentView.xZoom[NAVIGATION_ARRANGEMENT]).to_equal(96u);
		expect(song.f.song->persistentView.arrangementYScroll).to_equal(1);
		scroll.set_follow_mode(true);
		expect(song.f.song->persistentView.arrangerAutoScrollModeActive).to_be_true();
		expect(scroll.follow_mode()).to_be_true();
		scroll.set_follow_mode(false);
		expect(song.f.song->persistentView.arrangerAutoScrollModeActive).to_be_false();
		expect(scroll.follow_mode()).to_be_false();
	});

	it("maps the sidebar's rows from the y scroll: at 2 the third track first, none past the last", _ {
		ArrangedSong song;
		song.f.song->persistentView.arrangementYScroll = 2;
		const auto rows = ports::arrangement_rows().rows_on_screen();
		expect(rows[0]).to_equal(std::optional{song.track(2)});
		expect(rows[1]).to_equal(std::optional{song.track(3)});
		expect(rows[2]).to_equal(std::optional{song.track(4)});
		for (std::size_t y = 3; y < rows.size(); ++y) {
			expect(rows[y].has_value()).to_be_false();
		}
		song.f.song->persistentView.arrangementYScroll = -1;
		const auto below = ports::arrangement_rows().rows_on_screen();
		expect(below[0].has_value()).to_be_false();
		expect(below[1]).to_equal(std::optional{song.track(0)});
	});

	it("answers the arrangement's end, the default zoom limit for a short one, and whether any track solos", _ {
		ArrangedSong song;
		const bind::ArrangementRows& rows = ports::arrangement_rows();
		expect(rows.length()).to_equal(5 * song.loop); // the white instance's end
		// Shorter than a screen at the default arranger zoom (half a default clip a column): that zoom.
		expect(rows.max_zoom()).to_equal(static_cast<uint32_t>(song.loop / 2));
		expect(rows.any_soloing()).to_be_false();
		ports::launch_actions().solo_in_arrangement(song.track(0));
		expect(rows.any_soloing()).to_be_true();
	});

	it("reaches the live position where a track records into the arrangement past the last instance's end", _ {
		ArrangedSong song;
		const bind::ArrangementRows& rows = ports::arrangement_rows();
		song.outputs[1]->recordingInArrangement = true; // a track with no instances
		{
			const ArrangementPlaying playing{7 * song.loop}; // past the white instance's end at five loops
			expect(rows.length()).to_equal(7 * song.loop);
		}
		{
			const ArrangementPlaying playing{3 * song.loop}; // short of it: the instances' end stands
			expect(rows.length()).to_equal(5 * song.loop);
		}
		song.outputs[1]->recordingInArrangement = false;
		{
			const ArrangementPlaying playing{7 * song.loop}; // no track records: the play position is not the end
			expect(rows.length()).to_equal(5 * song.loop);
		}
	});

	it("has no play position stopped, and the arrangement's while it plays", _ {
		ArrangedSong song;
		expect(ports::arrangement_rows().play_position().has_value()).to_be_false();
		{
			const ArrangementPlaying playing{96};
			expect(ports::arrangement_rows().play_position()).to_equal(std::optional{96});
			currentPlaybackMode = &session;
			expect(ports::arrangement_rows().play_position().has_value()).to_be_false();
		}
		expect(ports::arrangement_rows().play_position().has_value()).to_be_false();
	});
});
describe arrangement_rows_rehosted("scenes/arranger ArrangementRows over the song, by id", $ {
	it("maps the rows from the song's y scroll", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		currentSong->persistentView.arrangementYScroll = 2;
		const auto rows = ports::arrangement_rows().rows_on_screen();
		expect(rows[0]).to_equal(std::optional{ar::track(2)});
		expect(rows[3]).to_equal(std::optional{ar::track(5)});
		expect(rows[4].has_value()).to_be_false();
	});

	it("answers the length and zoom limit legacy's arranger answered", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		const bind::ArrangementRows& rows = ports::arrangement_rows();
		expect(rows.length()).to_equal(13 * ar::bar()); // the empty instance at bar 12, a bar long
		// Longer than a screen at the default zoom (1536 ticks): a 48-tick screen (3 ticks a column) doubled until it
		// holds the 4992 ticks (6144), doubled once more, over the 16 columns.
		expect(ar::bar()).to_equal(384);
		expect(rows.max_zoom()).to_equal(768u);
	});

	it("writes the navigation and the follow mode to the song", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		bind::ArrangementScroll& scroll = ports::arrangement_scroll();
		scroll.set_navigation({.x_scroll = 4 * ar::bar(), .x_zoom = 96, .y_scroll = 1});
		expect(ports::arrangement_rows().navigation())
		    .to_equal(bind::ArrangementNavigation{.x_scroll = 4 * ar::bar(), .x_zoom = 96, .y_scroll = 1});
		scroll.set_follow_mode(true);
		expect(currentSong->persistentView.arrangerAutoScrollModeActive).to_be_true();
	});
});
// clang-format on

namespace {

/// @brief The facts raised since the last drain, taken.
deluge::base::notify::DirtySet drained() {
	return deluge::base::notify::dirty().drain();
}

/// @return 1 when @p fact is in @p set: the matcher's number.
int32_t has(const deluge::base::notify::DirtySet& set, deluge::base::notify::Dirty fact) {
	return set.has(fact) ? 1 : 0;
}

/// @brief One tick of the arrangement playing, @p before ticks into the song, and the facts it raised. The song's
///        tracks' clip instances are at their own places; the tick lands on the one that starts at @p before + 1.
deluge::base::notify::DirtySet tick_arrangement(int32_t before) {
	(void)drained();
	{
		ArrangementPlaying playing{before};
		playbackHandler.swungTicksTilNextEvent = 2147483646;
		arrangement.doTickForward(1);
	}
	return drained();
}

} // namespace

// clang-format off
describe arrangement_playback_facts("playback::Arrangement raises facts, whatever view is up", $ {
	it("tells the knobs a clip instance began, and asks no view for a structural redraw", _ {
		ArrangedSong song;
		const deluge::base::notify::DirtySet raised = tick_arrangement(-1);
		expect(has(raised, deluge::base::notify::Dirty::ActiveClipChanged)).to_equal(1);
		expect(has(raised, deluge::base::notify::Dirty::OutputChanged)).to_equal(0);
	});

	it("leaves an automation view's held press screen as it is when a clip instance begins", _ {
		ArrangedSong song;
		const deluge::base::notify::DirtySet raised = tick_arrangement(-1);
		expect(deluge::ui::scenes::automation::AutomationScene::keeps_held_screen(raised)).to_equal(true);
	});

	it("asks for MIDI follow's feedback when an instance makes its clip the track's active one, not when it was already", _ {
		ArrangedSong song;
		expect(has(tick_arrangement(-1), deluge::base::notify::Dirty::FollowFeedback)).to_equal(0);
		const deluge::base::notify::DirtySet raised = tick_arrangement(4 * song.loop - 1);
		expect(has(raised, deluge::base::notify::Dirty::FollowFeedback)).to_equal(1);
		expect(deluge::ui::scenes::automation::AutomationScene::keeps_held_screen(raised)).to_equal(true);
	});

	it("asks for the sidebar when a session clip's instance begins, not for an arrangement-only clip's", _ {
		ArrangedSong song;
		expect(has(tick_arrangement(-1), deluge::base::notify::Dirty::GridSidebar)).to_equal(1);
		expect(has(tick_arrangement(4 * song.loop - 1), deluge::base::notify::Dirty::GridSidebar)).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(arrangement_rows_spec, arrangement_launch_actions, arrangement_rows, arrangement_rows_rehosted,
            arrangement_playback_facts)
