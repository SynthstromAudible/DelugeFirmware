// deluge.storage.files.name_order: the order the browser lists a folder in.
#include <cppspec.hpp>

#include "support/matchers/order_matchers.h"
#include "support/spec_main.h"

import std;
import deluge.storage.files.name_order;

namespace files = deluge::storage::files;
using deluge::test::matchers::sort_after;
using deluge::test::matchers::sort_before;
using deluge::test::matchers::sort_with;

namespace {

/// The browser's order of a folder whose names are plain text.
std::weak_ordering plain(std::string_view a, std::string_view b) {
	return files::compare_names(a, b);
}

/// The browser's order of a folder whose names may be notes (a sample folder).
std::weak_ordering notes(std::string_view a, std::string_view b) {
	return files::compare_names(a, b, {.note_names = true});
}

} // namespace

// clang-format off
describe name_order("deluge.storage.files.name_order", ${
	context("names", _ {
		it("compares digit runs as numbers", _ {
			expect("SONG2.XML").to(sort_before("SONG10.XML", plain));
			expect("SONG10.XML").to(sort_after("SONG2.XML", plain));
			expect("SONG185.XML").to(sort_with("SONG185.XML", plain));
			expect("10").to(sort_after("9", plain));
			expect("2.XML").to(sort_before("10.XML", plain));
		});

		it("sorts a lettered sub-slot after its bare number", _ {
			expect("SONG185.XML").to(sort_before("SONG185A.XML", plain));
			expect("SONG185A.XML").to(sort_before("SONG185B.XML", plain));
		});

		it("ignores case", _ {
			expect("song2.xml").to(sort_with("SONG2.XML", plain));
			expect("A.XML").to(sort_with("a.xml", plain));
			expect("B").to(sort_after("a", plain));
		});

		it("sorts '.' and then '_' before anything else", _ {
			expect("KIT.1").to(sort_before("KIT_1", plain));
			expect("KIT_1").to(sort_before("KIT1", plain));
			expect("KIT.1").to(sort_before("KITA", plain));
			expect("KIT_A").to(sort_before("KITA", plain));
			expect("Z").to(sort_after("_", plain));
		});

		it("sorts a name before the longer names it begins", _ {
			expect("AB").to(sort_before("ABC", plain));
			expect("").to(sort_before("A", plain));
		});

		it("breaks a tie between equal numbers by their padding, more zeros first", _ {
			expect("SONG01.XML").to(sort_before("SONG1.XML", plain));
			expect("SONG1.XML").to(sort_after("SONG01.XML", plain));
			expect("SONG001.XML").to(sort_before("SONG01.XML", plain));
			expect("007").to(sort_before("7", plain));
		});
	});

	context("note names", _ {
		it("orders notes as pitches, octaves from C", _ {
			expect("B2.WAV").to(sort_before("C3.WAV", notes));
			expect("G3.WAV").to(sort_before("A3.WAV", notes));
			expect("A3.WAV").to(sort_after("C3.WAV", notes));
			expect("C-1.WAV").to(sort_before("C1.WAV", notes));
			expect("PIANO C3.WAV").to(sort_before("PIANO C10.WAV", notes));
			expect("C10.WAV").to(sort_after("C9.WAV", notes));
		});

		it("puts a sharp above its letter and a flat below", _ {
			expect("C3.WAV").to(sort_before("C#3.WAV", notes));
			expect("C#3.WAV").to(sort_before("Db3.WAV", notes));
			expect("Db3.WAV").to(sort_before("D3.WAV", notes));
			expect("E#3").to(sort_before("F3", notes));
		});

		it("sorts a note before a name that is not one", _ {
			expect("C3.WAV").to(sort_before("CAT.WAV", notes));
			expect("SNARE1").to(sort_before("SNARE2", notes));
		});

		it("compares plainly when note names are off", _ {
			expect("A3.WAV").to(sort_before("C3.WAV", plain));
			expect("C3.WAV").to(sort_after("C#3.WAV", plain));
		});
	});

	context("fixes", _ {
		it("reads octave 0 as a note", _ {
			expect("C0.WAV").to(sort_before("C1.WAV", notes));
		});

		it("reads an upper-case flat, as the card stores names", _ {
			expect("C#3.WAV").to(sort_before("DB3.WAV", notes));
			expect("DB3.WAV").to(sort_before("D3.WAV", notes));
			expect("CB3").to(sort_before("C3", notes));
		});

		it("breaks a tie between equal pitches by their spelling, the longer first, so no two names are equivalent", _ {
			expect("C03.WAV").to(sort_before("C3.WAV", notes));
			expect("C3.WAV").to(sort_after("C03.WAV", notes));
			expect("C-0.WAV").to(sort_before("C0.WAV", notes));
			expect("C-0.WAV").to(sort_before("C00.WAV", notes));
			expect("PIANO C3 A.WAV").to(sort_before("PIANO C03 B.WAV", notes));
		});

		it("compares digit runs of any length", _ {
			expect("SONG99999999999999999999").to(sort_after("SONG99999999999999999998", plain));
			expect("SONG99999999999999999999").to(sort_before("SONG100000000000000000000", plain));
		});

		it("keeps a note with a huge octave a note", _ {
			expect("C3000").to(sort_before("CAT", notes));
		});

		it("breaks padding ties one way, ignoring case", _ {
			expect("00").to(sort_before("0", plain));
			expect("0A").to(sort_with("0a", plain));
		});
	});
});
// clang-format on

DELUGE_SPEC(name_order_spec, name_order)
