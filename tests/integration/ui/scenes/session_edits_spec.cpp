/// @file
/// @brief The host's `SessionEdits` on the eight-clip song: what each edit makes of the song, and each refusal.

#include "project/clip_address.h"
#include "project/track_kind.h"
#include "support/session_rig.h"

#include "gui/ui/shell_host/session_edits.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "support/session_song.h"
#include "ui/scenes/bind/ports/session_edits.h"

#include <cstdint>
#include <expected>
#include <string>

#include "cppspec.hpp"
#include "project/clip_address.h"
#include "project/track_kind.h"
#include "support/spec_main.h"
#include <cstdint>
#include <expected>
#include <optional>

namespace ss = deluge::ui::test::session;
using deluge::project::ClipAddress;
using deluge::project::TrackKind;
using deluge::ui::scenes::bind::ClipPlace;
using deluge::ui::scenes::bind::EditRefusal;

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
		expect(refusal_of(edits.remove_clip(clip_at(0)))).to_equal(static_cast<int>(EditRefusal::FinalClip));
		expect(clip_count()).to_equal(1);
	});

	it("turns an empty clip alone on its track into an audio clip, and refuses a track with another clip", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		auto& edits = deluge::gui::shell_host::session_edits();
		expect(refusal_of(edits.convert_to_audio(clip_at(5)))).to_equal(-1);
		expect(ss::type_letter(*currentSong->live.clips.session_clips[5])).to_equal('a');
		expect(refusal_of(edits.convert_to_audio(clip_at(0))))
		    .to_equal(static_cast<int>(EditRefusal::InstrumentHasClips));
		expect(ss::type_letter(*currentSong->live.clips.session_clips[0])).to_equal('s');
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
});
// clang-format on

DELUGE_SPEC(session_edits_spec, session_edits)
