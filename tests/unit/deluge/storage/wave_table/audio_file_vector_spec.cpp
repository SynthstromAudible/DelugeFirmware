// tests/unit/deluge/storage/wave_table/audio_file_vector_spec.cpp
#include "definitions_cxx.hpp"
#include "storage/audio/audio_file.h"
#include "storage/audio/audio_file_vector.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "cppspec.hpp"

namespace {

/// An audio file of a type, at a path: only what the vector reads.
struct Fake final : AudioFile {
	Fake(AudioFileType type, std::string path) : AudioFile(type) { filePath = std::move(path); }
	[[nodiscard]] size_t allocatedSize() const override { return sizeof(Fake); }
};

} // namespace

// clang-format off
describe audio_file_vector("audio file vector", $ {
	it("finds every resident file of one path, however many types share it", _ {
		Fake before{AudioFileType::SAMPLE, "SAMPLES/A.WAV"};
		Fake after{AudioFileType::SAMPLE, "SAMPLES/C.WAV"};
		std::array<Fake, 4> same{Fake{AudioFileType::FLOAT_WAVETABLE, "SAMPLES/B.WAV"},
		                         Fake{AudioFileType::FLOAT_WAVETABLE_2D, "SAMPLES/B.WAV"},
		                         Fake{AudioFileType::SAMPLE, "SAMPLES/B.WAV"},
		                         Fake{AudioFileType::WAVETABLE, "SAMPLES/b.wav"}};
		AudioFileVector files;
		expect(files.insertElement(&before).has_value()).to_equal(true);
		expect(files.insertElement(&after).has_value()).to_equal(true);
		for (Fake& f : same) { expect(files.insertElement(&f).has_value()).to_equal(true); }
		for (Fake& f : same) {
			const int32_t i = files.searchForExactObject(&f);
			expect(i).to_be_greater_than(-1);
			expect(files[i]).to_equal(static_cast<AudioFile*>(&f));
			const int32_t t = files.searchForType("SAMPLES/B.WAV", f.type);
			expect(t).to_be_greater_than(-1);
			expect(files[t]).to_equal(static_cast<AudioFile*>(&f));
		}
		expect(files[files.searchForExactObject(&before)]).to_equal(static_cast<AudioFile*>(&before));
		expect(files[files.searchForExactObject(&after)]).to_equal(static_cast<AudioFile*>(&after));
		expect(files.searchForType("SAMPLES/A.WAV", AudioFileType::WAVETABLE)).to_equal(-1);
		expect(files.searchForType("SAMPLES/Z.WAV", AudioFileType::SAMPLE)).to_equal(-1);
	});
});

CPPSPEC_SPEC(audio_file_vector)
