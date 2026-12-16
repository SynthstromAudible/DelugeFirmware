/// @file
/// @brief The arrangement fakes of `support/note_edit_fakes.h`: each makes a call and the line it recorded, or the
///        vector it answers from, is asserted. The note-editing fakes are asserted beside the ports they stand for
///        (`note_edits_port_spec`, `note_row_edits_spec`, `note_writes_spec`, `clip_commands_spec`,
///        `note_clipboard_spec`, and `kit_row_gestures_spec`, `clip_quantize_spec` and `clip_transpose_spec` for
///        `RecordingClipEdits`).

#include "project/topology/ids.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_audition.h"
#include "ui/scenes/services/follow.h"

#include "support/note_edit_fakes.h"

#include "fakes.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace project = deluge::project;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::scenes::bind::test::FakeTransport;
using deluge::ui::scenes::spec::FakeArrangementRows;
using deluge::ui::scenes::spec::RecordingArrangementEdits;
using deluge::ui::scenes::spec::RecordingArrangementScroll;
using deluge::ui::scenes::spec::RecordingTrackAudition;

// clang-format off
describe note_edit_fakes_group("the arrangement fakes the lanes' specs reuse", $ {
	it("answers FakeArrangementRows from its public vectors, instances by the range asked", _ {
		FakeArrangementRows rows;
		const project::TrackId first{3};
		const project::TrackId second{5};
		rows.track_list = {{.track = first, .name = "one"}, {.track = second, .muted = true, .name = "two"}};
		rows.instances_by[first] = {
		    {.instance = project::InstanceId{1}, .pos = 0, .length = 96},
		    {.instance = project::InstanceId{2}, .pos = 96, .length = 96},
		};
		rows.position = 100;
		rows.length_ticks = 192;
		rows.zoom_limit = 4096;
		rows.nav = {.x_scroll = 8, .x_zoom = 48, .y_scroll = 1};
		rows.rows = {first, second};
		rows.soloing = true;
		rows.vu = true;

		const std::vector<bind::ArrangementTrack> tracks = rows.tracks();
		expect(tracks.size()).to_equal(size_t{2});
		expect(tracks[0].name).to_equal(std::string{"one"});
		expect(tracks[1].name).to_equal(std::string{"two"});
		expect(tracks[1].muted).to_be_true();
		const std::vector<bind::ArrangementInstance> late = rows.instances(first, 96, 192);
		expect(late.size()).to_equal(size_t{1});
		expect(std::to_underlying(late[0].instance)).to_equal(uint32_t{2});
		expect(rows.instances(first, 0, 192).size()).to_equal(size_t{2});
		expect(rows.instances(second, 0, 192).empty()).to_be_true();
		expect(rows.play_position()).to_equal(std::optional<int32_t>{100});
		expect(rows.length()).to_equal(192);
		expect(rows.max_zoom()).to_equal(uint32_t{4096});
		expect(rows.navigation().x_scroll).to_equal(8);
		expect(rows.navigation().x_zoom).to_equal(uint32_t{48});
		expect(rows.navigation().y_scroll).to_equal(1);
		expect(std::to_underlying(*rows.rows_on_screen()[1])).to_equal(uint32_t{5});
		expect(rows.rows_on_screen()[2].has_value()).to_be_false();
		expect(rows.any_soloing()).to_be_true();
		expect(rows.vu_meter()).to_be_true();
	});

	it("takes the arranger's playback start from FakeTransport, which the playback's end scrolls back by", _ {
		FakeArrangementRows rows;
		rows.nav = {.x_scroll = 0, .x_zoom = 24, .y_scroll = 0};
		RecordingArrangementScroll scroll;
		scroll.rows = &rows;
		FakeTransport transport;
		deluge::ui::scenes::services::Follow follow;
		follow.playback_started(0);
		follow.reassess(true, 5 * 24, rows.nav); // following, the cursor five squares from the left edge
		bind::Ports ports{};
		ports.arrangement = &rows;
		ports.arrangement_scroll = &scroll;
		ports.transport = &transport;
		ports.follow = &follow;
		deluge::ui::scenes::arranger::ArrangerScene scene;
		scene.set_ports(&ports);

		scene.playback_ended(false); // the transport names no arrangement playback: nothing scrolls
		expect(scroll.calls).to_equal(std::vector<std::string>{});

		// Begun at square 30: the screen goes to the cursor's there, five squares behind it.
		transport.playback_start = 30 * 24;
		scene.playback_ended(false);
		expect(scroll.calls).to_equal(std::vector<std::string>{"set_navigation 600 24 0"});
		scene.set_ports(nullptr);
	});

	it("records RecordingArrangementScroll's writes, and moves the rows fake's navigation they name", _ {
		FakeArrangementRows rows;
		RecordingArrangementScroll scroll;
		scroll.rows = &rows;

		scroll.set_navigation({.x_scroll = 16, .x_zoom = 24, .y_scroll = 2});
		scroll.set_follow_mode(true);

		expect(scroll.calls).to_equal(std::vector<std::string>{"set_navigation 16 24 2", "set_follow_mode on"});
		expect(scroll.follow_mode()).to_be_true();
		expect(rows.navigation().x_scroll).to_equal(16);
		expect(rows.navigation().x_zoom).to_equal(uint32_t{24});
		expect(rows.navigation().y_scroll).to_equal(2);
	});

	it("records RecordingArrangementEdits' calls by id, and answers its refusal when one is set", _ {
		RecordingArrangementEdits edits;
		edits.next_instance = project::InstanceId{7};

		const auto added = edits.add_instance({.track = project::TrackId{2}, .pos = 96}, project::ClipId{3}, 48);
		(void)edits.set_instance_clip(project::TrackId{2}, project::InstanceId{7}, std::nullopt);
		(void)edits.shift_time(96, -48);
		edits.refusal = deluge::ui::scenes::bind::EditRefusal::Overlaps;
		const auto moved = edits.move_instance(project::TrackId{2}, project::InstanceId{7},
		                                       {.track = project::TrackId{5}, .pos = 0});

		expect(std::to_underlying(*added)).to_equal(uint32_t{7});
		expect(moved.has_value()).to_be_false();
		expect(edits.calls).to_equal(std::vector<std::string>{"add_instance 2@96 3 +48", "set_instance_clip 2.7 -",
		                                                      "shift_time 96 -48", "move_instance 2.7 5@0"});
	});

	it("records RecordingTrackAudition's calls by track id", _ {
		RecordingTrackAudition audition;

		audition.begin_audition(project::TrackId{4});
		audition.point_knobs(project::TrackId{4});
		audition.end_audition(project::TrackId{4});

		expect(audition.calls).to_equal(
		    std::vector<std::string>{"begin_audition 4", "point_knobs 4", "end_audition 4"});
	});
});
// clang-format on

DELUGE_SPEC(note_edit_fakes_spec, note_edit_fakes_group)
