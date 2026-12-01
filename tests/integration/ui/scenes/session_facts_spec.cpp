/// @file
/// @brief The host's `SessionFacts` against the song and transport legacy's session view reads.

#include "support/differential/differential.h"
#include "support/session_rig.h"

#include "gui/ui/shell_host/shell_host.h"
#include "gui/views/session_view.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/session_facts.h"

#include "cppspec.hpp"

#include <cstring>
#include <string>
#include <vector>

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

	it("reads a launch the legacy view makes on its next read", _ {
		ss::Rig rig;
		g_rig = &rig;
		g_playing = false;
		ss::LegacySide legacy{enter_eight_clips};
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
		for (size_t x = 0; x < tracks.size(); ++x) {
			Output* legacy_track = sessionView.getOutputFromPad(static_cast<int32_t>(x), 0);
			expect(tracks[x]).to_equal(legacy_track != nullptr ? legacy_track->id().value_or(0) : 0u);
		}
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

	it("draws a clip's row as legacy's rows layout draws it", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		const SessionFacts& facts = deluge::gui::shell_host::session_facts();
		std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)sessionView.renderMainPads(0xFF, PadLEDs::image, occupancy, true);
		const auto clips = facts.clips();
		for (size_t i = 0; i < clips.size(); ++i) {
			const auto row = facts.row_image(clips[i].clip);
			for (size_t x = 0; x < 16; ++x) {
				const RGB legacy = PadLEDs::image[i][x];
				expect(row.pads[x].r).to_equal(legacy.r);
				expect(row.pads[x].g).to_equal(legacy.g);
				expect(row.pads[x].b).to_equal(legacy.b);
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(session_facts_spec, session_facts)
