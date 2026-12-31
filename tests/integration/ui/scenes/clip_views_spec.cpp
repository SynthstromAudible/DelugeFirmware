/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */
// A clip's view as the render reads it (model/clip/clip_view.h): given before the render can reach the clip, and
// changed only by a take.

#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_view.h"
#include "model/song/song.h"
#include "support/session_song.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <tuple>

#include "cppspec.hpp"

namespace {

namespace spec = deluge::ui::scenes::spec;
namespace ss = deluge::ui::test::session;
using deluge::model::ClipView;

/// @brief The eight-clip song, made current, and its audio clip.
struct ViewsSong {
	spec::SongFixture f;
	AudioClip* audio{nullptr};

	ViewsSong() {
		ss::build_song(f, ss::SongKind::EightClips);
		for (Clip* clip : f.song->live.clips.session_clips) {
			if (clip->type == ClipType::AUDIO) {
				audio = static_cast<AudioClip*>(clip);
			}
		}
	}
};

/// @return @p clip's view as the render reads it.
ClipView render_view(const Clip& clip) {
	const deluge::memory::RenderBlock on_render;
	return clip.played_view();
}

} // namespace

// clang-format off
describe clip_views("model::ClipView: a clip's view, as the render reads it", $ {
	it("gives a clip the view of its records as it is listed", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		clip.setLoopLength(clip.loopLength() + 96); // written while listed: the render keeps its view until a take
		const ClipView kept = render_view(clip);
		ClipArray list;
		static_cast<void>(list.insertClipAt(&clip, 0)); // listed again: the render may reach it as it stands
		const ClipView listed = render_view(clip);
		const std::tuple got{kept == deluge::model::view_of(clip), listed == deluge::model::view_of(clip)};
		expect(got).to_equal(std::tuple{false, true});
	});

	it("gives an audio clip's view its record's attack and voice priority", _ {
		ViewsSong s;
		const ClipView view = render_view(*s.audio);
		expect(std::tuple{view.attack, view.voice_priority})
		    .to_equal(std::tuple{s.audio->attack(), s.audio->voicePriority()});
	});

	it("keeps the view a clip was listed with until a take, its record written since", _ {
		ViewsSong s;
		Clip& clip = *s.f.song->live.clips.session_clips[0];
		const int32_t listed = render_view(clip).loop_length;
		clip.setLoopLength(listed * 2);
		expect(render_view(clip).loop_length).to_equal(listed);
	});
});
// clang-format on

CPPSPEC_SPEC(clip_views)
