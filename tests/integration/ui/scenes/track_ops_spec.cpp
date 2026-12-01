/// @file
/// @brief The host's `TrackEdits` on the eight-clip song, and `services::TrackOps`' buttons over a recording port.

#include "support/session_rig.h"

#include "gui/ui/shell_host/shell_host.h"
#include "model/clip/clip.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/output.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/track_edits.h"
#include "ui/scenes/services/track_ops.h"

#include "cppspec.hpp"

#include <string>
#include <vector>

#include "support/spec_main.h"

namespace ss = deluge::ui::test::session;
namespace bind = deluge::ui::scenes::bind;
using deluge::project::ClipAddress;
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

/// @brief Records every call as a line.
struct RecordingTracks final : bind::TrackEdits {
	std::vector<std::string> calls;
	std::expected<void, EditRefusal> change_type(ClipAddress c, TrackKind k) override {
		calls.push_back("type " + std::to_string(c.clip_id) + " " + std::to_string(static_cast<int>(k)));
		return {};
	}
	void open_preset_browser(ClipAddress c, TrackKind k) override {
		calls.push_back("browser " + std::to_string(c.clip_id) + " " + std::to_string(static_cast<int>(k)));
	}
	void navigate_preset(ClipAddress c, int8_t offset) override {
		calls.push_back("preset " + std::to_string(c.clip_id) + " " + std::to_string(offset));
	}
	void shift_track_colour(uint32_t output, int8_t offset, bool fine) override {
		calls.push_back("colour " + std::to_string(output) + " " + std::to_string(offset) + (fine ? " fine" : ""));
	}
};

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
		deluge::gui::shell_host::track_edits().navigate_preset(clip_at(5), 1);
		expect(channel()).to_equal(before + 1);
	});

	it("moves a track's colour a hue step at a time, skipping 0, or an eighth of the wheel", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		Output* const output = currentSong->live.clips.session_clips[0]->output;
		const uint32_t id = output->id().value_or(0);
		output->setColour(191);
		deluge::gui::shell_host::track_edits().shift_track_colour(id, 1, true);
		expect(static_cast<int>(output->colour)).to_equal(192);
		output->setColour(-1);
		deluge::gui::shell_host::track_edits().shift_track_colour(id, 1, true);
		expect(static_cast<int>(output->colour)).to_equal(1);
		output->setColour(10);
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
});
// clang-format on

DELUGE_SPEC(track_ops_spec, track_ops)
