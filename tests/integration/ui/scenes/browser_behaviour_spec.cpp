/// @file
/// @brief What typing does to a browser's selection and name: a first character that is no letter or digit types
///        nothing, a typed letter that was already predicted only moves the cursor on, and a letter no entry starts
///        either puts the selected name back or, for a save browser, keeps the new name with nothing selected. The
///        listing is a fake lister's; no card is read.

// Before <cppspec.hpp>: it #defines `it`, which collides with locals named `it` in the headers this pulls in.
#include "support/card_access.h"

#include "ui/scenes/browser/core/file_browse.h"

#include "fakes.h"

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using deluge::ui::scenes::browser::FileBrowse;
using deluge::ui::scenes::spec::QuietAudio;

namespace {

/// @brief A browse core over a fake lister holding ALPHA, BETA, GAMMA and _SECRET, landed with nothing typed.
struct TypingRig {
	FileBrowse core;
	deluge::ui::scenes::bind::test::FakeLister lister;
	explicit TypingRig(bool keep_unmatched = false) {
		core.set_lister(&lister);
		core.begin(FileBrowse::Config{.keep_unmatched_text = keep_unmatched});
		core.open("SONGS", "", "SONGS");
		lister.land("SONGS", {{"ALPHA.XML", false}, {"BETA.XML", false}, {"GAMMA.XML", false}, {"_SECRET.XML", false}});
		core.advance();
		(void)core.collect();
		core.edit().cursor = 0;
	}
	~TypingRig() { core.end(); }
	TypingRig(const TypingRig&) = delete;
	TypingRig& operator=(const TypingRig&) = delete;
	[[nodiscard]] std::string upper_text() const {
		std::string s{core.entered_text()};
		for (char& c : s) {
			c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
		}
		return s;
	}
};

} // namespace

// clang-format off
describe browser_behaviour("typing into a browser's name", $ {
	it("types nothing for a first character that is no letter or digit", _ {
		QuietAudio quiet;
		TypingRig r;
		const std::string before{r.core.entered_text()};
		const int32_t selected = r.core.file_index();
		for (const char c : {'_', '-', ' ', '.'}) {
			(void)r.core.type_char(c); // _SECRET starts with one, and still is not found by typing it
			expect(std::string{r.core.entered_text()}).to_equal(before);
			expect(r.core.file_index()).to_equal(selected);
			expect(r.core.edit().cursor).to_equal(static_cast<int16_t>(0));
		}
	});

	it("selects the entry a typed first letter starts, and only moves on when the next letter was predicted", _ {
		QuietAudio quiet;
		TypingRig r;
		(void)r.core.type_char('B');
		expect(r.upper_text()).to_equal(std::string{"BETA"});
		const int32_t selected = r.core.file_index();
		to_be_at_least(expect(selected), 0);
		expect(r.core.edit().cursor).to_equal(static_cast<int16_t>(1));
		const std::string name{r.core.entered_text()};
		(void)r.core.type_char('E'); // the entry's own next letter, in either case
		expect(std::string{r.core.entered_text()}).to_equal(name);
		expect(r.core.file_index()).to_equal(selected);
		expect(r.core.edit().cursor).to_equal(static_cast<int16_t>(2));
	});

	it("puts the selected name back, and the cursor where it was, for a letter no entry continues", _ {
		QuietAudio quiet;
		TypingRig r;
		(void)r.core.type_char('B');
		const int32_t selected = r.core.file_index();
		(void)r.core.type_char('Z');
		expect(r.upper_text()).to_equal(std::string{"BETA"});
		expect(r.core.file_index()).to_equal(selected);
		expect(r.core.edit().cursor).to_equal(static_cast<int16_t>(1));
	});

	it("keeps a new name as typed, with no entry selected, in a browser that takes one", _ {
		QuietAudio quiet;
		TypingRig r{/*keep_unmatched=*/true};
		(void)r.core.type_char('B');
		(void)r.core.type_char('Z');
		expect(r.upper_text()).to_equal(std::string{"BZ"});
		expect(r.core.file_index()).to_equal(-1);
	});
});
// clang-format on

DELUGE_SPEC(browser_behaviour_spec, browser_behaviour)
