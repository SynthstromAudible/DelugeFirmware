#include "music/western/spelling.h"
#include "util/string.h"
#include <bits/basic_string.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include <cppspec.hpp>

extern "C" void putchar_(char c) {
	putchar(c);
}

// clang-format off
describe string("deluge::string", ${
	using namespace deluge;
	using namespace std::literals;
	context("fromInt", _ {
		it("converts an integer into a string", _ {
			expect(string::fromInt(42)).to_equal("42"s);
		});

		it("left-pads with '0's", _ {
			expect(string::fromInt(42, 3)).to_equal("042"s);
		});

		it("converts zero", _ {
			expect(string::fromInt(0)).to_equal("0"s);
			expect(string::fromInt(0, 3)).to_equal("000"s);
		});

		it("pads a negative number after its sign", _ {
			expect(string::fromInt(-7)).to_equal("-7"s);
			expect(string::fromInt(-7, 3)).to_equal("-007"s);
		});

		it("converts the extremes", _ {
			expect(string::fromInt(INT32_MAX)).to_equal("2147483647"s);
			expect(string::fromInt(INT32_MIN)).to_equal("-2147483648"s);
		});

		it("never shortens a number longer than the padding", _ {
			expect(string::fromInt(12345, 3)).to_equal("12345"s);
		});
	});

	context("fromFloat", _ {
		it("converts a float into a string", _ {
			expect(string::fromFloat(3.14, 2)).to_equal("3.14"s);
		});

		it("rounds to the given precision", _ {
			expect(string::fromFloat(3.14159, 3)).to_equal("3.142"s);
		});
	});

	context("fromSlot", _ {
		it("converts a slot and sub-slot into a string", _ {
			expect(string::fromSlot(3, 1)).to_equal("3B"s);
		});

		it("left-pads the slot with '0's", _ {
			expect(string::fromSlot(3, 1, 3)).to_equal("003B"s);
		});
	});

	context("fromNoteCode", _ {
		it("converts a note code into a string", _ {
			expect(string::fromNoteCode(60)).to_equal("C3"s);
		});

		it("appends the octave number", _ {
			expect(string::fromNoteCode(63, nullptr, true)).to_equal("D#3"s);
		});

		it("does not append the octave number", _ {
			expect(string::fromNoteCode(60, nullptr, false)).to_equal("C"s);
		});

		it("returns the length without the accidental", _ {
			size_t length;
			expect(string::fromNoteCode(63, &length)).to_equal("D#3"s);
			expect(length).to_equal(2);
		});

		it("uses the correct octave for negative note codes", _ {
			expect(string::fromNoteCode(0)).to_equal("C-2"s);
			expect(string::fromNoteCode(11)).to_equal("B-2"s);
			expect(string::fromNoteCode(-1)).to_equal("B-3"s);
			expect(string::fromNoteCode(-12)).to_equal("C-3"s);
			expect(string::fromNoteCode(-13)).to_equal("B-4"s);
		});

		it("handles multi-digit octaves and the int32_t extremes", _ {
			expect(string::fromNoteCode(-86)).to_equal("A#-10"s);
			expect(string::fromNoteCode(INT32_MIN)).to_equal("E-178956973"s);
			expect(string::fromNoteCode(INT32_MAX)).to_equal("G178956968"s);
			// Longest possible output; noteCodeToString() callers size buffers with kNoteCodeStringBufferSize (13)
			expect(string::fromNoteCode(INT32_MIN + 2)).to_equal("F#-178956973"s);
		});
	});

	context("noteNameForFileName", _ {
		it("writes a flat as a plain b", _ {
			expect(string::noteNameForFileName(1, deluge::music::western::Spelling::Flats, false)).to_equal("Db"s);
			expect(string::noteNameForFileName(70, deluge::music::western::Spelling::Flats, false)).to_equal("Bb"s);
			expect(string::noteNameForFileName(61, deluge::music::western::Spelling::Flats, true)).to_equal("Db3"s);
		});
		it("writes a sharp and a natural as they are, with the octave as asked", _ {
			expect(string::noteNameForFileName(1, deluge::music::western::Spelling::Sharps, false)).to_equal("C#"s);
			expect(string::noteNameForFileName(64, deluge::music::western::Spelling::Flats, false)).to_equal("E"s);
			expect(string::noteNameForFileName(61, deluge::music::western::Spelling::Sharps, true)).to_equal("C#3"s);
		});
	});

	context("caselessEquals", _ {
		it("compares two equal strings", _ {
			expect(string::caselessEquals("a123!", "A123!")).to_equal(true);
			expect(string::caselessEquals("", "")).to_equal(true);
			expect(string::caselessEquals("hapsf8asg ", "hapsf8asg ")).to_equal(true);
		});
		it("compares to unequal strings", _ {
			expect(string::caselessEquals("a123!", "A123! ")).to_equal(false);
			expect(string::caselessEquals("a123!", "A123")).to_equal(false);
			expect(string::caselessEquals("a123!", "A123?")).to_equal(false);
		});
	});
});

CPPSPEC_SPEC(string);
