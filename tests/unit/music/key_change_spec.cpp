#include "support/printers/pitch_class_set_printer.h"

#include <cstdint>
#include <optional>
#include <variant>

import deluge.music.key_change;

#include <cppspec.hpp>

using namespace deluge::music;

namespace {

const Key kCMajor{.mode = PitchClassSet{0, 2, 4, 5, 7, 9, 11}, .root = 0};
const PitchClassSet kAeolian{0, 2, 3, 5, 7, 8, 10};

} // namespace

// clang-format off
describe key_change("KeyChange: a change of scale by scale degree or by degree letter", ${
	it("goes by degree letter between scales of up to seven notes", _ {
		ScaleMapper mapper;
		const NotesInUse in_use{.anchors = PitchClassSet{0, 4, 7}, .pitches = PitchClassSet{0, 4, 7}};
		const std::optional<KeyChange> change = scale_change_to(kCMajor, kAeolian, in_use, mapper);
		expect(change.has_value()).to_be_true();
		expect(std::holds_alternative<western::LetterChange>(*change)).to_be_true();
		expect(source_scale(*change)).to_equal(kCMajor.mode);
		expect(target_scale(*change)).to_equal(kAeolian);
	});

	it("goes by scale degree from a scale of more than seven notes", _ {
		ScaleMapper mapper;
		const Key octatonic{.mode = PitchClassSet{0, 1, 3, 4, 6, 7, 9, 10}, .root = 0};
		const PitchClassSet target{0, 2, 3, 5, 6, 8, 9, 11};
		const NotesInUse in_use{.anchors = PitchClassSet{0, 3}, .pitches = PitchClassSet{0, 3}};
		const std::optional<KeyChange> change = scale_change_to(octatonic, target, in_use, mapper);
		expect(change.has_value()).to_be_true();
		expect(std::holds_alternative<ScaleChange>(*change)).to_be_true();
		expect(source_scale(*change)).to_equal(octatonic.mode);
		expect(target_scale(*change)).to_equal(target);
	});

	it("names the target's note for each letter", _ {
		const std::optional<western::LetterChange> change = western::letter_change(kCMajor, kAeolian);
		expect(change.has_value()).to_be_true();
		expect(change->source()).to_equal(kCMajor.mode);
		expect(change->target()).to_equal(kAeolian);
		expect(change->mapping().target_primary[2]).to_equal(std::optional<uint8_t>{3}); // the 3rd: E to Eb
	});

	it("keeps every pitch when no degree moves", _ {
		expect(ScaleChange{kCMajor.mode, kAeolian}.is_identity()).to_be_true();
	});
});
// clang-format on

CPPSPEC_SPEC(key_change)
