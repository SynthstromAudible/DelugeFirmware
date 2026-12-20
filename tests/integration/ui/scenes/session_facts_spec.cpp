/// @file
/// @brief The host's `SessionFacts` against the song and transport legacy's session view reads.

#include "definitions_cxx.hpp"
#include "project/lane_write_scope.h"
#include "project/track_kind.h"
#include "support/differential/differential.h"
#include "support/popup_capture.h"
#include "support/session_rig.h"

#include "gui/ui/shell_host/session_facts.h"
#include "gui/views/session_root.h"
#include "model/clip/clip.h"
#include "model/edits/audio_input_for.h"
#include "model/instrument/midi_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/song/song.h"
#include "processing/audio_output.h"
#include "support/session_song.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/session/session_scene.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <variant>
#include <vector>

#include "ui/views/oled/clip_name.h"
#include "ui/views/oled/session_main.h"

#include "definitions_cxx.hpp"
#include "project/arrangement.h"
#include "project/clip_address.h"
#include "project/track_kind.h"
#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ss = deluge::ui::test::session;
using deluge::project::TrackKind;
using deluge::ui::scenes::bind::SessionClipFact;
using deluge::ui::scenes::bind::SessionFacts;

namespace {

ss::Rig* g_rig = nullptr;
bool g_playing = false;

void enter_eight_clips() {
	g_rig->reseed(ss::SongKind::EightClips);
	if (g_playing) {
		ss::Rig::play();
	}
}

/// @brief The mode the eight-clip song's audio track enters in.
AudioOutputMode g_audio_mode = AudioOutputMode::player;

void enter_eight_clips_in_mode() {
	g_rig->reseed(ss::SongKind::EightClips);
	deluge::edits::audioModeFor(*static_cast<AudioOutput*>(currentSong->live.clips.session_clips[7]->output),
	                            g_audio_mode);
}

/// @brief The channels the eight-clip song's MIDI and CV tracks enter on, both unnamed.
struct UnnamedChannels {
	int32_t midi = 0;
	int32_t suffix = -1;
	int32_t cv = 0;
};
UnnamedChannels g_channels{};

void enter_eight_clips_on_channels() {
	g_rig->reseed(ss::SongKind::EightClips);
	auto* const midi = static_cast<MIDIInstrument*>(currentSong->live.clips.session_clips[5]->output);
	auto* const cv = static_cast<NonAudioInstrument*>(currentSong->live.clips.session_clips[6]->output);
	midi->name.clear();
	cv->name.clear();
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		midi->setChannel(g_channels.midi);
		midi->setChannelSuffix(g_channels.suffix);
		cv->setChannel(g_channels.cv);
	}
}

/// @brief The name line of the session's held-clip screen, or "not the names".
std::string held_name() {
	const deluge::ui::views::oled::SessionMain screen = deluge::ui::scenes::session::session_scene().present_oled();
	const auto* const names = std::get_if<deluge::ui::views::oled::ClipNameScreen>(&screen);
	return names != nullptr ? std::string{names->name} : std::string{"not the names"};
}

/// @brief The facts' clips as kind letters and sections, in order.
std::string kinds_and_sections(const std::vector<SessionClipFact>& clips) {
	std::string out;
	for (const SessionClipFact& c : clips) {
		out += c.audio ? 'a' : "skmc?"[static_cast<int>(c.kind) < 4 ? static_cast<int>(c.kind) : 4];
		out += std::to_string(c.section);
	}
	return out;
}

/// @brief A colour as `r,g,b`.
std::string rgb_text(const deluge::ui::scenes::bind::PadColour& c) {
	return std::to_string(c.r) + "," + std::to_string(c.g) + "," + std::to_string(c.b);
}

} // namespace

// clang-format off
describe session_facts("scenes/session the host's SessionFacts", $ {
	it("lists the session clips in order with their kinds and sections", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		const SessionFacts& facts = deluge::gui::shell_host::session_facts();
		const auto clips = facts.clips();
		expect(clips.size()).to_equal(size_t{8});
		expect(kinds_and_sections(clips)).to_equal(std::string{"s0s1s2k0k1m1c2a0"});
		expect(clips[0].clip.clip_id).to_equal(currentSong->live.clips.session_clips[0]->id());
		expect(clips[0].active).to_equal(true);
		expect(clips[1].active).to_equal(false);
		expect(clips[1].output_id).to_equal(clips[0].output_id);
	});

	it("answers an audio clip's row as its peaks' brightness, the scene's to colour", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		const SessionFacts& facts = deluge::gui::shell_host::session_facts();
		const auto clips = facts.clips();
		const auto image = facts.row_image(clips[7].clip);
		expect(image.waveform).to_have_value();
		expect(std::ranges::count(image.pads, deluge::ui::scenes::bind::PadColour{})).to_equal(std::ptrdiff_t{16});
		expect(facts.row_image(clips[0].clip).waveform.has_value()).to_be_false();
	});

	it("reads a launch the legacy view makes on its next read", _ {
		ss::Rig rig;
		g_rig = &rig;
		g_playing = false;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::ShimSide legacy{enter_eight_clips, popups};
		legacy.enter();
		const SessionFacts& facts = deluge::gui::shell_host::session_facts();
		expect(facts.clips()[7].active).to_equal(true);
		legacy.feed(diff::Step::pad(16, 7, true), diff::kFirstFrameMs + 1);
		legacy.feed(diff::Step::pad(16, 7, false), diff::kFirstFrameMs + 2);
		expect(facts.clips()[7].active).to_equal(false);
		expect(facts.launch_countdown().has_value()).to_equal(false);

		g_playing = true;
		legacy.enter();
		legacy.feed(diff::Step::pad(16, 7, true), diff::kFirstFrameMs + 1);
		legacy.feed(diff::Step::pad(16, 7, false), diff::kFirstFrameMs + 2);
		expect(facts.clips()[7].armed).to_equal(true);
		expect(facts.launch_countdown().has_value()).to_equal(true);
		expect(facts.launch_countdown().value_or(0)).to_be_greater_than(0);
		g_playing = false;
		g_rig = nullptr;
	});

	it("lays the grid's tracks out as legacy's grid does and finds a track's clip in a section", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		const SessionFacts& facts = deluge::gui::shell_host::session_facts();
		const auto tracks = facts.grid_tracks();
		expect(tracks.size()).to_equal(size_t{6});
		const auto clips = facts.clips();
		const auto kit_second = facts.clip_at(clips[3].output_id, 1);
		expect(kit_second.has_value()).to_equal(true);
		expect(kit_second.value_or(SessionClipFact{}).clip.clip_id).to_equal(clips[4].clip.clip_id);
		expect(facts.clip_at(clips[3].output_id, 2).has_value()).to_equal(false);
		currentSong->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
		// Legacy's grid order (`gridTrackIndexFromTrack`): the tracks with a clip, the last output first.
		std::vector<uint32_t> legacy_order;
		for (Output* o = currentSong->live.media.first_output; o != nullptr; o = o->next) {
			if (o->getActiveClip() != nullptr) {
				legacy_order.insert(legacy_order.begin(), o->id().value_or(0));
			}
		}
		expect(std::vector<uint32_t>(tracks.begin(), tracks.end())).to_equal(legacy_order);
	});

	it("reads the sections' colours and repeats and the resting screen", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		const SessionFacts& facts = deluge::gui::shell_host::session_facts();
		currentSong->project.arrangement.sections[2].num_repetitions = 3;
		expect(facts.section(2).repeats).to_equal(3);
		expect(rgb_text(facts.section(0).colour)).not_().to_equal(rgb_text(facts.section(1).colour));
		const auto screen = facts.screen();
		expect(screen.song_name).to_equal(std::string{});
		expect(screen.tempo).to_equal(std::string{"120"});
		expect(screen.root_and_scale).not_().to_equal(std::string{});
		expect(facts.any_soloing()).to_equal(false);
		expect(facts.arrangement_playing()).to_equal(false);
	});

	it("names an unnamed MIDI or CV track's held clip by its channel, as main's View::drawOutputNameFromDetails does", _ {
		ss::Rig rig;
		g_rig = &rig;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::SceneSide scene{enter_eight_clips_on_channels, popups};
		// main: a MIDI channel below 16 is `slotToString(channel + 1, channelSuffix, …)`, the zones "Lower" and
		// "Upper", anything else "Transpose"; a CV channel below `both` is `intToString(channel + 1)`, else "1 and 2".
		// A CV track's channel stays within 0 to `both`: `CVInstrument::setChannel` makes it a mode, which has no value
		// below 0.
		const std::vector<UnnamedChannels> rounds{{.midi = 0, .suffix = -1, .cv = 0},  {.midi = 0, .suffix = 0, .cv = 1},
		                                          {.midi = 15, .suffix = 2, .cv = 2},  {.midi = -1, .suffix = -1, .cv = 0},
		                                          {.midi = 16, .suffix = -1, .cv = 0}, {.midi = 17, .suffix = -1, .cv = 0},
		                                          {.midi = 55, .suffix = -1, .cv = 0}};
		std::string seen;
		for (const UnnamedChannels& round : rounds) {
			g_channels = round;
			scene.enter();
			scene.feed(diff::Step::pad(0, 5, true), diff::kFirstFrameMs + 1);
			seen += held_name() + " / ";
			scene.feed(diff::Step::pad(0, 5, false), diff::kFirstFrameMs + 2);
			scene.enter();
			scene.feed(diff::Step::pad(0, 6, true), diff::kFirstFrameMs + 1);
			seen += held_name() + "; ";
			scene.feed(diff::Step::pad(0, 6, false), diff::kFirstFrameMs + 2);
		}
		expect(seen).to_equal(std::string{"1 / 1; 1A / 2; 16C / 1 and 2; 0 / 1; Lower / 1; Upper / 1; Transpose / 1; "});
		g_channels = {};
		g_rig = nullptr;
	});

	it("names a held audio clip's track by its mode, as main's View::displayOutputName does", _ {
		ss::Rig rig;
		g_rig = &rig;
		deluge::ui::scenes::spec::PopupCapture popups;
		ss::SceneSide scene{enter_eight_clips_in_mode, popups};
		std::string seen;
		for (const AudioOutputMode mode : {AudioOutputMode::player, AudioOutputMode::sampler, AudioOutputMode::looper}) {
			g_audio_mode = mode;
			scene.enter();
			scene.feed(diff::Step::pad(0, 7, true), diff::kFirstFrameMs + 1);
			const deluge::ui::views::oled::SessionMain screen =
			    deluge::ui::scenes::session::session_scene().present_oled();
			const auto* const names = std::get_if<deluge::ui::views::oled::ClipNameScreen>(&screen);
			seen += names != nullptr ? std::string{names->type_text} : std::string{"not the names"};
			seen += "; ";
			scene.feed(diff::Step::pad(0, 7, false), diff::kFirstFrameMs + 2);
		}
		expect(seen).to_equal(std::string{"Audio Player; Audio Sampler; Audio Looper; "});
		g_audio_mode = AudioOutputMode::player;
		g_rig = nullptr;
	});
});
// clang-format on

DELUGE_SPEC(session_facts_spec, session_facts)
