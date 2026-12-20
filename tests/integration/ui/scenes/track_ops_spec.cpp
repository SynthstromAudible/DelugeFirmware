/// @file
/// @brief The host's `TrackEdits` on the eight-clip song, and `services::TrackOps`' buttons over a recording port.

#include "project/clip_address.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "support/session_rig.h"

#include "gui/ui/shell_host/track_edits.h"
#include "model/clip/clip.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/output.h"
#include "model/song/song.h"
#include "support/session_song.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/track_edits.h"
#include "ui/scenes/services/track_ops.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "project/clip_address.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ss = deluge::ui::test::session;
namespace bind = deluge::ui::scenes::bind;
using deluge::project::ClipAddress;
using deluge::project::TrackId;
using deluge::project::TrackKind;
using deluge::ui::scenes::bind::EditRefusal;
using deluge::ui::scenes::services::TrackOps;

namespace {

ClipAddress clip_at(int32_t index) {
	return ClipAddress{.clip_id = currentSong->live.clips.session_clips[index]->id()};
}

int refusal_of(const std::expected<void, EditRefusal>& r) {
	return r ? -1 : static_cast<int>(r.error());
}

/// @brief Records every call as a line; the track-addressed members answer as the host does when nothing refuses.
struct RecordingTracks final : bind::TrackEdits {
	std::vector<std::string> calls;
	/// What change_track_type answers, as the host refuses: none changes the type.
	std::optional<EditRefusal> track_type_refusal;
	std::expected<void, EditRefusal> change_type(ClipAddress c, TrackKind k) override {
		calls.push_back("type " + std::to_string(c.clip_id) + " " + std::to_string(static_cast<int>(k)));
		return {};
	}
	void open_preset_browser(ClipAddress c, TrackKind k) override {
		calls.push_back("browser " + std::to_string(c.clip_id) + " " + std::to_string(static_cast<int>(k)));
	}
	std::expected<void, EditRefusal> navigate_preset(ClipAddress c, int8_t offset) override {
		calls.push_back("preset " + std::to_string(c.clip_id) + " " + std::to_string(offset));
		return {};
	}
	void shift_track_colour(uint32_t output, int8_t offset, bool fine) override {
		calls.push_back("colour " + std::to_string(output) + " " + std::to_string(offset) + (fine ? " fine" : ""));
	}
	std::expected<void, EditRefusal> create_track(int32_t place) override {
		calls.push_back("create " + std::to_string(place));
		return std::unexpected{EditRefusal::Pending};
	}
	std::expected<void, EditRefusal> change_track_type(TrackId t, TrackKind k) override {
		calls.push_back("track type " + id(t) + " " + std::to_string(static_cast<int>(k)));
		if (track_type_refusal) {
			return std::unexpected{*track_type_refusal};
		}
		return {};
	}
	std::expected<void, EditRefusal> open_track_preset_browser(TrackId t, TrackKind k) override {
		calls.push_back("track browser " + id(t) + " " + std::to_string(static_cast<int>(k)));
		return {};
	}
	void step_track_preset(TrackId t, int8_t offset) override {
		calls.push_back("track preset " + id(t) + " " + std::to_string(offset));
	}
	std::expected<void, EditRefusal> convert_track_to_audio(TrackId t) override {
		calls.push_back("audio " + id(t));
		return {};
	}
	bool move_track(TrackId t, int8_t direction) override {
		calls.push_back("move " + id(t) + " " + std::to_string(direction));
		return true;
	}
	void track_moves_scrolled(TrackId t) override { calls.push_back("moves scrolled " + id(t)); }
	void end_track_moves(TrackId t) override { calls.push_back("moves end " + id(t)); }
	std::expected<void, EditRefusal> delete_track(TrackId t) override {
		calls.push_back("delete " + id(t));
		return {};
	}

private:
	static std::string id(TrackId t) { return std::to_string(std::to_underlying(t)); }
};

/// @brief A TrackOps over @p tracks alone.
TrackOps ops_over(RecordingTracks& tracks) {
	static bind::Ports ports{};
	ports.track_edits = &tracks;
	TrackOps ops;
	ops.set_ports(&ports);
	return ops;
}

} // namespace

// clang-format off
describe track_ops("scenes/session the host's TrackEdits and TrackOps", $ {
	it("changes an empty synth clip's track to MIDI, and refuses an audio clip's", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		auto& tracks = deluge::gui::shell_host::track_edits();
		expect(refusal_of(tracks.change_type(clip_at(2), TrackKind::MIDI_OUT))).to_equal(-1);
		expect(ss::type_letter(*currentSong->live.clips.session_clips[2])).to_equal('m');
		expect(refusal_of(tracks.change_type(clip_at(7), TrackKind::SYNTH)))
		    .to_equal(static_cast<int>(EditRefusal::CantConvertType));
		expect(ss::type_letter(*currentSong->live.clips.session_clips[7])).to_equal('a');
	});

	it("steps a MIDI track's preset (its channel)", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		auto channel = [] {
			return static_cast<NonAudioInstrument*>(currentSong->live.clips.session_clips[5]->output)->getChannel();
		};
		const int32_t before = channel();
		expect(refusal_of(deluge::gui::shell_host::track_edits().navigate_preset(clip_at(5), 1))).to_equal(-1);
		expect(channel()).to_equal(before + 1);
	});

	it("moves a track's colour a hue step at a time, skipping 0, or an eighth of the wheel", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		Output* const output = currentSong->live.clips.session_clips[0]->output;
		const uint32_t id = output->id().value_or(0);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			output->setColour(191);
		}
		deluge::gui::shell_host::track_edits().shift_track_colour(id, 1, true);
		expect(static_cast<int>(output->colour)).to_equal(192);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			output->setColour(-1);
		}
		deluge::gui::shell_host::track_edits().shift_track_colour(id, 1, true);
		expect(static_cast<int>(output->colour)).to_equal(1);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			output->setColour(10);
		}
		deluge::gui::shell_host::track_edits().shift_track_colour(id, 1, false);
		expect(static_cast<int>(output->colour)).to_equal(32);
	});

	it("sends a type button to change_type, LOAD with a synth or kit to the browser, SELECT to the preset", _ {
		RecordingTracks recording;
		bind::Ports ports{};
		ports.track_edits = &recording;
		TrackOps ops;
		ops.set_ports(&ports);
		ops.type_button(ClipAddress{4}, TrackKind::KIT, false);
		ops.type_button(ClipAddress{4}, TrackKind::KIT, true);
		ops.type_button(ClipAddress{4}, TrackKind::MIDI_OUT, true);
		expect(ops.select_turn(ClipAddress{4}, -1)).to_equal(true);
		ops.colour_turn(9, 2, false);
		expect(recording.calls)
		    .to_equal(std::vector<std::string>{"type 4 1", "browser 4 1", "type 4 2", "preset 4 -1", "colour 9 2"});
	});

	it("passes back a held track's KIT refusal", _ {
		RecordingTracks recording;
		TrackOps ops = ops_over(recording);
		recording.track_type_refusal = EditRefusal::NotEmpty;
		const std::optional<EditRefusal> refused = ops.type_button(TrackId{7}, TrackKind::KIT, false);
		expect(static_cast<int>(refused.value_or(EditRefusal::Pending))).to_equal(static_cast<int>(EditRefusal::NotEmpty));
		expect(recording.calls).to_equal(std::vector<std::string>{"track type 7 1"});
	});

	it("counts a held track's type still acquiring its preset as no refusal", _ {
		RecordingTracks recording;
		TrackOps ops = ops_over(recording);
		recording.track_type_refusal = EditRefusal::Pending;
		expect(ops.type_button(TrackId{7}, TrackKind::SYNTH, false).has_value()).to_equal(false);
		expect(recording.calls).to_equal(std::vector<std::string>{"track type 7 0"});
	});

	it("opens the preset browser on a held track for LOAD with SYNTH", _ {
		RecordingTracks recording;
		TrackOps ops = ops_over(recording);
		expect(ops.type_button(TrackId{7}, TrackKind::SYNTH, true).has_value()).to_equal(false);
		expect(recording.calls).to_equal(std::vector<std::string>{"track browser 7 0"});
	});

	it("changes a held track's type for LOAD with MIDI", _ {
		RecordingTracks recording;
		TrackOps ops = ops_over(recording);
		expect(ops.type_button(TrackId{7}, TrackKind::MIDI_OUT, true).has_value()).to_equal(false);
		expect(recording.calls).to_equal(std::vector<std::string>{"track type 7 2"});
	});

	it("steps a held track's preset for a SELECT turn", _ {
		RecordingTracks recording;
		TrackOps ops = ops_over(recording);
		expect(ops.select_turn(TrackId{7}, -1)).to_equal(true);
		expect(recording.calls).to_equal(std::vector<std::string>{"track preset 7 -1"});
	});

	it("records the track-addressed members through the port, as a lane's spec reads them", _ {
		RecordingTracks recording;
		bind::TrackEdits& tracks = recording;
		expect(refusal_of(tracks.create_track(2))).to_equal(static_cast<int>(EditRefusal::Pending));
		(void)tracks.change_track_type(TrackId{7}, TrackKind::KIT);
		(void)tracks.open_track_preset_browser(TrackId{7}, TrackKind::SYNTH);
		tracks.step_track_preset(TrackId{7}, 1);
		(void)tracks.convert_track_to_audio(TrackId{7});
		expect(tracks.move_track(TrackId{7}, -1)).to_equal(true);
		(void)tracks.delete_track(TrackId{7});
		expect(recording.calls)
		    .to_equal(std::vector<std::string>{"create 2", "track type 7 1", "track browser 7 0", "track preset 7 1",
		                                       "audio 7", "move 7 -1", "delete 7"});
	});
});
// clang-format on

DELUGE_SPEC(track_ops_spec, track_ops)
