#include "project/iterance.h"
#include "project/note.h"
#include "project/note_codec.h"

#include <cstdint>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {
std::vector<Note> two_notes() {
	return {Note{.pos = 0, .length = 24}, Note{.pos = 48, .length = 12, .velocity = 90}};
}
} // namespace

// clang-format off
describe note_fingerprint("a note row's notes fingerprint", ${
	it("is the same for the same notes", _ {
		expect(notes_fingerprint(two_notes())).to_equal(notes_fingerprint(two_notes()));
	});

	it("changes when a note moves, lengthens, or changes velocity, probability, iterance, fill or lift", _ {
		const uint32_t before = notes_fingerprint(two_notes());
		auto moved = two_notes(); moved[1].pos = 72;
		auto longer = two_notes(); longer[0].length = 25;
		auto louder = two_notes(); louder[1].velocity = 91;
		auto rarer = two_notes(); rarer[0].probability = 10;
		auto iterated = two_notes(); iterated[0].iterance = kIteranceFirst;
		auto filled = two_notes(); filled[0].fill = 1;
		auto lifted = two_notes(); lifted[1].lift = 20;
		for (const auto& changed : {moved, longer, louder, rarer, iterated, filled, lifted}) {
			expect(notes_fingerprint(changed)).not_().to_equal(before);
		}
	});

	it("changes when a note is added or removed", _ {
		auto added = two_notes(); added.push_back(Note{.pos = 96});
		auto removed = two_notes(); removed.pop_back();
		expect(notes_fingerprint(added)).not_().to_equal(notes_fingerprint(two_notes()));
		expect(notes_fingerprint(removed)).not_().to_equal(notes_fingerprint(two_notes()));
		expect(notes_fingerprint(std::span<const Note>{})).not_().to_equal(notes_fingerprint(removed));
	});
});

CPPSPEC_SPEC(note_fingerprint)
