// project::EditKeepAlive: what the UI is editing, published for the model: the reclaim spares it, the render matches
// automation against its owner, and the model asks through it for the knobs to move.
#include "project/edit_keep_alive.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/song.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::EditKeepAlive;
using deluge::project::OwnerId;
using deluge::project::OwnerKey;
using deluge::project::Song;

namespace {

OwnerKey clip_owner(uint32_t clip_id) {
	return OwnerKey{.owner = OwnerId::clip(clip_id), .clip_id = clip_id};
}

} // namespace

// clang-format off
describe edit_keep_alive_spec_body("project::EditKeepAlive", ${
	it("keeps what it was given and nothing else", _ {
		EditKeepAlive set;
		set.publish(clip_owner(7), 7U, 3U, nullptr);
		expect(set.keeps_clip(7)).to_equal(true);
		expect(set.keeps_clip(8)).to_equal(false);
		expect(set.keeps_drum(3)).to_equal(true);
		expect(set.keeps_drum(4)).to_equal(false);
		expect(set.owner()).to_equal(std::optional<OwnerKey>{clip_owner(7)});
		expect(set.on_clip()).to_equal(true);
	});

	it("is on the song when it was given no clip", _ {
		EditKeepAlive set;
		set.publish(OwnerKey{.owner = OwnerId::song(), .clip_id = std::nullopt}, std::nullopt, std::nullopt, nullptr);
		expect(set.on_clip()).to_equal(false);
		expect(set.keeps_clip(0)).to_equal(false);
	});

	it("forgets a going clip's owner and only that clip's", _ {
		EditKeepAlive set;
		set.publish(clip_owner(7), 7U, std::nullopt, nullptr);
		expect(set.forget_clip(8)).to_equal(false);
		expect(set.keeps_clip(7)).to_equal(true);
		expect(set.forget_clip(7)).to_equal(true);
		expect(set.keeps_clip(7)).to_equal(false);
		expect(set.owner().has_value()).to_equal(false);
	});

	it("forgets an instrument's override for a going clip with the clip", _ {
		EditKeepAlive set;
		set.publish(OwnerKey{.owner = OwnerId::instrument(2), .clip_id = 7}, 7U, std::nullopt, nullptr);
		expect(set.forget_clip(7)).to_equal(true);
		expect(set.owner().has_value()).to_equal(false);
	});

	it("hands a focus request over once", _ {
		EditKeepAlive set;
		set.request_focus(5);
		expect(set.take_focus_request()).to_equal(std::optional<uint32_t>{5});
		expect(set.take_focus_request().has_value()).to_equal(false);
	});

	it("forgets the knobs at a song's retire only when they are on that song", _ {
		Song outgoing;
		Song incoming;
		EditKeepAlive set;
		set.publish(clip_owner(7), 7U, 3U, &incoming);
		expect(set.forget_song(outgoing)).to_equal(false);
		expect(set.keeps_clip(7)).to_equal(true);
		expect(set.owner()).to_equal(std::optional<OwnerKey>{clip_owner(7)});
		expect(set.forget_song(incoming)).to_equal(true);
		expect(set.keeps_clip(7)).to_equal(false);
		expect(set.owner().has_value()).to_equal(false);
	});

	it("forgets knobs published on no song record at any song's retire", _ {
		Song outgoing;
		EditKeepAlive set;
		set.publish(clip_owner(7), 7U, std::nullopt, nullptr);
		expect(set.forget_song(outgoing)).to_equal(true);
		expect(set.keeps_clip(7)).to_equal(false);
	});

	it("forgets everything on a swap", _ {
		EditKeepAlive set;
		set.publish(clip_owner(7), 7U, 3U, nullptr);
		set.request_focus(7);
		set.forget_all();
		expect(set.keeps_clip(7)).to_equal(false);
		expect(set.keeps_drum(3)).to_equal(false);
		expect(set.owner().has_value()).to_equal(false);
		expect(set.take_focus_request().has_value()).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(edit_keep_alive_spec, edit_keep_alive_spec_body)
