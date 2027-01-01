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
// The render's reads of a clip's fields, of a clip list and of the output list are counted: the starting figures the
// later waves burn down to zero (util/render_model_writes.h).

#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/output.h"
#include "model/project_bridge/media_pool.h"
#include "model/song/song.h"
#include "support/session_song.h"
#include "support/song_fixture.h"
#include "util/render_model_writes.h"

#include <cstdint>

#include "cppspec.hpp"

namespace {

namespace spec = deluge::ui::scenes::spec;
namespace ss = deluge::ui::test::session;

/// @brief The eight-clip song, made current, and its audio clip.
struct ReadsSong {
	spec::SongFixture f;
	AudioClip* audio{nullptr};

	ReadsSong() {
		ss::build_song(f, ss::SongKind::EightClips);
		for (Clip* clip : f.song->live.clips.session_clips) {
			if (clip->type == ClipType::AUDIO) {
				audio = static_cast<AudioClip*>(clip);
			}
		}
	}
};

/// @brief One walk of @p song's outputs: how many it passes.
uint32_t walk_outputs(Song& song) {
	uint32_t outputs = 0;
	for (Output* o = song.live.media.first_output; o != nullptr; o = o->next) {
		outputs++;
	}
	return outputs;
}

/// @brief The five reads the legs count, once each.
void read_each(ReadsSong& s) {
	(void)s.f.clip->fields();
	(void)s.audio->attack();
	s.f.clip->update_fields([](auto& fields) { fields.colour_offset = fields.colour_offset; });
	(void)s.f.song->live.clips.session_clips.size();
	(void)walk_outputs(*s.f.song);
}

} // namespace

// clang-format off
describe render_reads("the render's reads of clip fields, clip lists and outputs", $ {
	it("counts a clip's fields read on the render", _ {
		ReadsSong s;
		const deluge::RenderReads before = deluge::render_reads();
		{
			const deluge::memory::RenderBlock on_render;
			const deluge::RenderReadProbe probe; // counted, not faulted
			(void)s.f.clip->fields();
		}
		const deluge::RenderReads after = deluge::render_reads();
		expect(after.clip_fields - before.clip_fields).to_equal(1u);
	});

	it("counts an audio clip's record read on the render", _ {
		ReadsSong s;
		expect(s.audio).not_().to_be_null();
		const deluge::RenderReads before = deluge::render_reads();
		{
			const deluge::memory::RenderBlock on_render;
			const deluge::RenderReadProbe probe; // counted, not faulted
			(void)s.audio->doc(); // attack() on the render reads the clip's view (Clip::played_view())
		}
		const deluge::RenderReads after = deluge::render_reads();
		expect(after.clip_fields - before.clip_fields).to_equal(1u);
	});

	it("counts an update's read", _ {
		ReadsSong s;
		const deluge::RenderReads before = deluge::render_reads();
		{
			const deluge::memory::RenderBlock on_render;
			const deluge::RenderReadProbe probe; // counted, not faulted
			s.f.clip->update_fields([](auto& fields) { fields.colour_offset = fields.colour_offset; });
		}
		const deluge::RenderReads after = deluge::render_reads();
		expect(after.clip_fields - before.clip_fields).to_equal(1u);
	});

	it("faults a clip's fields read on the render, and an audio clip's record", _ {
		ReadsSong s;
		const uint32_t before = deluge::render_clip_field_read_faults();
		auto* const hook = deluge::set_clip_field_read_hook(nullptr); // made on purpose: the audit notes no site
		{
			const deluge::memory::RenderBlock on_render;
			(void)s.f.clip->fields();
			(void)s.audio->doc();
		}
		static_cast<void>(deluge::set_clip_field_read_hook(hook));
		const uint32_t faults = deluge::render_clip_field_read_faults() - before;
		deluge::excuse_clip_field_read_faults(faults); // nor judges the faults
		expect(faults).to_equal(2u);
	});

	it("faults no clip field read a probe makes on purpose, and counts it read", _ {
		ReadsSong s;
		const uint32_t faults = deluge::render_clip_field_read_faults();
		const deluge::RenderReads before = deluge::render_reads();
		{
			const deluge::memory::RenderBlock on_render;
			const deluge::RenderReadProbe probe;
			(void)s.f.clip->fields();
		}
		const std::tuple got{deluge::render_clip_field_read_faults() - faults,
		                     deluge::render_reads().clip_fields - before.clip_fields};
		expect(got).to_equal(std::tuple{0u, 1u});
	});

	it("faults no clip field read off the render", _ {
		ReadsSong s;
		const uint32_t before = deluge::render_clip_field_read_faults();
		read_each(s);
		expect(deluge::render_clip_field_read_faults() - before).to_equal(0u);
	});

	it("counts a clip list read on the render", _ {
		ReadsSong s;
		const deluge::RenderReads before = deluge::render_reads();
		{
			const deluge::memory::RenderBlock on_render;
			(void)s.f.song->live.clips.session_clips.size();
		}
		const deluge::RenderReads after = deluge::render_reads();
		expect(after.clip_lists - before.clip_lists).to_equal(1u);
	});

	it("counts a walk of the outputs on the render", _ {
		ReadsSong s;
		const deluge::RenderReads before = deluge::render_reads();
		uint32_t passed = 0;
		{
			const deluge::memory::RenderBlock on_render;
			passed = walk_outputs(*s.f.song);
		}
		const deluge::RenderReads after = deluge::render_reads();
		expect(passed).to_be_greater_than(1u);
		expect(after.outputs - before.outputs).to_equal(1u);
	});

	it("counts no read off the render", _ {
		ReadsSong s;
		const deluge::RenderReads before = deluge::render_reads();
		read_each(s);
		const deluge::RenderReads after = deluge::render_reads();
		expect(after.clip_fields - before.clip_fields).to_equal(0u);
		expect(after.clip_lists - before.clip_lists).to_equal(0u);
		expect(after.outputs - before.outputs).to_equal(0u);
	});

	it("relinks without a read", _ {
		ReadsSong s;
		const deluge::RenderReads before = deluge::render_reads();
		Output** at = nullptr;
		{
			const deluge::memory::RenderBlock on_render;
			at = s.f.song->live.media.first_output.link();
		}
		const deluge::RenderReads after = deluge::render_reads();
		expect(at).not_().to_be_null();
		expect(after.outputs - before.outputs).to_equal(0u);
	});

	it("reads an empty head as null", _ {
		const deluge::bridge::OutputHead head;
		const deluge::RenderReads before = deluge::render_reads();
		Output* first = reinterpret_cast<Output*>(1);
		{
			const deluge::memory::RenderBlock on_render;
			first = head.head();
		}
		const deluge::RenderReads after = deluge::render_reads();
		expect(first).to_be_null();
		expect(after.outputs - before.outputs).to_equal(1u);
	});
});
// clang-format on

CPPSPEC_SPEC(render_reads)
