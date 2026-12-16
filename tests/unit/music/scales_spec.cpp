#include "music/pitch.h"
#include "music/pitch_class_set.h"
#include "music/scales.h"

#include "support/printers/pitch_class_set_printer.h"

#include "mock_panic.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include <cppspec.hpp>

using namespace deluge::music;

namespace {

struct Expected {
	std::string_view id;
	std::string_view name;
	PitchClassSet steps;
};

/// Today's presets, in today's order, with today's names and notes.
const std::array<Expected, 16> kToday{{
    {"major", "MAJOR", {0, 2, 4, 5, 7, 9, 11}},
    {"minor", "MINOR", {0, 2, 3, 5, 7, 8, 10}},
    {"dorian", "DORIAN", {0, 2, 3, 5, 7, 9, 10}},
    {"phrygian", "PHRYGIAN", {0, 1, 3, 5, 7, 8, 10}},
    {"lydian", "LYDIAN", {0, 2, 4, 6, 7, 9, 11}},
    {"mixolydian", "MIXOLYDIAN", {0, 2, 4, 5, 7, 9, 10}},
    {"locrian", "LOCRIAN", {0, 1, 3, 5, 6, 8, 10}},
    {"melodicMinor", "MELODIC MINOR", {0, 2, 3, 5, 7, 9, 11}},
    {"harmonicMinor", "HARMONIC MINOR", {0, 2, 3, 5, 7, 8, 11}},
    {"hungarianMinor", "HUNGARIAN MINOR", {0, 2, 3, 6, 7, 8, 11}},
    {"marva", "MARVA", {0, 1, 4, 6, 7, 9, 11}},
    {"arabian", "ARABIAN", {0, 2, 4, 5, 6, 8, 10}},
    {"wholeTone", "WHOLE TONE", {0, 2, 4, 6, 8, 10}},
    {"blues", "BLUES", {0, 3, 5, 6, 7, 10}},
    {"pentatonicMinor", "PENTATONIC MINOR", {0, 3, 5, 7, 10}},
    {"hirajoshi", "HIRAJOSHI", {0, 2, 3, 7, 8}},
}};

ScaleId id_of(std::string_view id) {
	return built_in_scales().find(id).value();
}

/// @brief A choice as text, so a mismatch prints which choice it was.
std::string shown(const DefaultScale& choice) {
	return std::string{choice_name(built_in_scales(), choice)};
}

std::string shown(const ScaleChoice& choice) {
	return std::string{choice_name(built_in_scales(), choice)};
}

/// @brief A lookup's scale as its stable id, or "none".
std::string id_text(std::optional<ScaleId> id) {
	return id ? std::string{built_in_scales().get(*id).id} : std::string{"none"};
}

} // namespace

// clang-format off
describe scales("music scales: the built-in presets, ScaleId, ScaleSet, the choices and their flash codes", ${
	it("lists today's presets in today's order", _ {
		const ScaleRegistry& r = built_in_scales();
		expect(r.size()).to_equal(kToday.size());
		std::size_t i = 0;
		for (const ScaleId id : r.ids()) {
			const ScaleDef& def = r.get(id);
			expect(std::string{def.id}).to_equal(std::string{kToday[i].id});
			expect(std::string{def.name}).to_equal(std::string{kToday[i].name});
			expect(def.steps).to_equal(kToday[i].steps);
			expect(std::string{def.tuning}).to_equal(std::string{kTwelveEdo});
			++i;
		}
		expect(i).to_equal(kToday.size());
		expect(r.get(id_of("hirajoshi")).steps).to_equal(PitchClassSet{0, 2, 3, 7, 8});
		expect(id_text(r.first())).to_equal(std::string{"major"});
	});

	it("gives every built-in a unique id that round-trips", _ {
		const ScaleRegistry& r = built_in_scales();
		for (const ScaleId id : r.ids()) {
			expect(r.index_of(r.find(r.get(id).id).value())).to_equal(r.index_of(id));
		}
		expect(id_text(r.find("ionian"))).to_equal(std::string{"none"});
	});

	it("matches a mode to its preset, and a user scale to none", _ {
		const ScaleRegistry& r = built_in_scales();
		expect(id_text(r.match(PitchClassSet{0, 2, 4, 5, 7, 9, 11}))).to_equal(std::string{"major"});
		expect(id_text(r.match(PitchClassSet{0, 1, 2}))).to_equal(std::string{"none"});
	});

	it("steps presets then the user scale and wraps", _ {
		const ScaleRegistry& r = built_in_scales();
		const ScaleChoice after_last = step_choice(r, id_of("hirajoshi"), Direction::Up);
		expect(shown(after_last)).to_equal(std::string{"USER"});
		expect(shown(step_choice(r, after_last, Direction::Up))).to_equal(std::string{"MAJOR"});
		expect(shown(step_choice(r, id_of("major"), Direction::Down))).to_equal(std::string{"USER"});
		expect(shown(step_choice(r, UserScale{}, Direction::Down))).to_equal(std::string{"HIRAJOSHI"});
		expect(shown(step_choice(r, id_of("major"), Direction::Up))).to_equal(std::string{"MINOR"});
	});

	it("names a choice as today's menus do", _ {
		expect(shown(DefaultScale{id_of("melodicMinor")})).to_equal(std::string{"MELODIC MINOR"});
		expect(shown(DefaultScale{UserScale{}})).to_equal(std::string{"USER"});
		expect(shown(DefaultScale{RandomScale{}})).to_equal(std::string{"RANDOM"});
		expect(shown(DefaultScale{NoScale{}})).to_equal(std::string{"NONE"});
	});

	it("re-enables the first scale when every scale is disabled", _ {
		const ScaleRegistry& r = built_in_scales();
		ScaleSet all;
		for (const ScaleId id : r.ids()) {
			all.add(id);
		}
		const ScaleSet fixed = with_one_enabled(r, all);
		expect(fixed.contains(r.first())).to_equal(false);
		expect(fixed.contains(id_of("minor"))).to_equal(true);

		ScaleSet some;
		some.add(id_of("major"));
		const ScaleSet kept = with_one_enabled(r, some);
		expect(kept.contains(id_of("major"))).to_equal(true);
		expect(kept.contains(id_of("minor"))).to_equal(false);
	});

	it("keeps a set of scales", _ {
		ScaleSet set;
		expect(set.empty()).to_equal(true);
		set.add(id_of("blues"));
		expect(set.contains(id_of("blues"))).to_equal(true);
		expect(set.contains(id_of("major"))).to_equal(false);
		set.remove(id_of("blues"));
		expect(set.empty()).to_equal(true);
	});

	it("reads and writes a set of scales as bits by place", _ {
		const ScaleRegistry& r = built_in_scales();
		ScaleSet set;
		set.add(id_of("minor"));
		set.add(id_of("hirajoshi"));
		expect(r.bits_of(set)).to_equal(uint64_t{0x8002});
		const ScaleSet back = r.set_from_bits(0x8002 | (uint64_t{1} << 40));
		expect(r.bits_of(back)).to_equal(uint64_t{0x8002});
	});

	it("round-trips every default scale through its flash code", _ {
		const ScaleRegistry& r = built_in_scales();
		for (const ScaleId id : r.ids()) {
			const DefaultScale choice{id};
			expect(shown(default_scale_from_flash_code(flash_code_of(choice)))).to_equal(shown(choice));
		}
		for (const DefaultScale choice : {DefaultScale{UserScale{}}, DefaultScale{RandomScale{}}, DefaultScale{NoScale{}}}) {
			expect(shown(default_scale_from_flash_code(flash_code_of(choice)))).to_equal(shown(choice));
		}
		expect(static_cast<int>(flash_code_of(id_of("arabian")))).to_equal(11);
		expect(static_cast<int>(flash_code_of(id_of("wholeTone")))).to_equal(kFlashCodeOffset6NoteScale);
		expect(static_cast<int>(flash_code_of(id_of("blues")))).to_equal(kFlashCodeOffset6NoteScale + 1);
		expect(static_cast<int>(flash_code_of(id_of("pentatonicMinor")))).to_equal(kFlashCodeOffset5NoteScale);
		expect(static_cast<int>(flash_code_of(id_of("hirajoshi")))).to_equal(kFlashCodeOffset5NoteScale + 1);
		expect(static_cast<int>(flash_code_of(UserScale{}))).to_equal(kFlashCodeUserScale);
		expect(static_cast<int>(flash_code_of(RandomScale{}))).to_equal(kFlashCodeRandomScale);
		expect(static_cast<int>(flash_code_of(NoScale{}))).to_equal(kFlashCodeNoScale);
	});

	it("reads code 7, the official firmware's random, as melodic minor, as today", _ {
		expect(shown(default_scale_from_flash_code(kOfficialFirmwareRandomScaleCode))).to_equal(std::string{"MELODIC MINOR"});
		expect(shown(default_scale_from_flash_code(6))).to_equal(std::string{"LOCRIAN"});
	});

	it("reads a gap code as no scale", _ {
		expect(shown(default_scale_from_flash_code(20))).to_equal(std::string{"NONE"});
		expect(shown(default_scale_from_flash_code(kFlashCodeOffset6NoteScale + 2))).to_equal(std::string{"NONE"});
		expect(shown(default_scale_from_flash_code(kFlashCodeOffset5NoteScale + 2))).to_equal(std::string{"NONE"});
	});
});

CPPSPEC_SPEC(scales)
