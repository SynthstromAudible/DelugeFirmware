// The host's session macros: the clip an output-cycle macro launches next.
#include "gui/ui/shell_host/session_macros.h"
#include "model/clip/clip.h"
#include "model/song/song.h"

#include "support/session_song.h"
#include "support/song_fixture.h"

#include "support/spec_main.h"

#include "cppspec.hpp"

#include <algorithm>
#include <vector>

namespace {

namespace spec = deluge::ui::scenes::spec;
namespace ss = deluge::ui::test::session;

/// @brief The boot song with @p extra more session clips on its synth, none of them active.
struct CycledSynth {
	spec::SongFixture f;
	std::vector<Clip*> clips;

	explicit CycledSynth(int extra) {
		ss::build_song(f, ss::SongKind::Boot);
		clips.push_back(f.clip);
		for (int i = 0; i < extra; ++i) {
			clips.push_back(ss::detail::add_clip_on_same_output(f.song, f.clip, 0));
		}
		for (Clip* clip : clips) {
			clip->activeIfNoSolo = false;
		}
	}
	/// @brief The index in `clips` of the clip the macro launches next, -1 for none.
	[[nodiscard]] int next() const {
		const Clip* next = deluge::gui::shell_host::next_session_clip_for(f.clip->output);
		const auto found = std::ranges::find(clips, next);
		return found == clips.end() ? -1 : static_cast<int>(found - clips.begin());
	}
};

} // namespace

// clang-format off
describe session_macros_host("shell_host session macros' output cycle", $ {
	it("launches the first clip when none plays", _ {
		CycledSynth song{2};
		expect(song.next()).to_equal(0);
	});

	it("launches the clip after the first that plays", _ {
		CycledSynth song{2};
		song.clips[0]->activeIfNoSolo = true;
		expect(song.next()).to_equal(1);
		song.clips[0]->activeIfNoSolo = false;
		song.clips[1]->activeIfNoSolo = true;
		expect(song.next()).to_equal(2);
	});

	it("goes round to the first after the last", _ {
		CycledSynth song{2};
		song.clips[2]->activeIfNoSolo = true;
		expect(song.next()).to_equal(0);
	});

	it("launches nothing when the one clip plays", _ {
		CycledSynth song{0};
		song.clips[0]->activeIfNoSolo = true;
		expect(song.next()).to_equal(-1);
	});
});
// clang-format on

DELUGE_SPEC(session_macros_host_spec, session_macros_host)
