// tests/unit/deluge/storage/wave_table/indexed_block_reader_spec.cpp
#include "definitions_cxx.hpp"
#include "libdeluge/file_io.h"
#include "storage/wave_table/indexed_block_reader.h"

#include "io/file.hpp"
#include "mock_file_io.h"

#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include "cppspec.hpp"

namespace {

constexpr std::size_t kBlock = 4096;

[[nodiscard]] std::byte at(std::size_t i) {
	return static_cast<std::byte>((i * 7) % 251);
}

} // namespace

// clang-format off
describe indexed_block_reader("indexed block reader", $ {
	before_each([] { mock_file_io_reset(); });
	it("fills the block its index names, in any order, past the first cluster", _ {
		const std::size_t size = (3 * kBlock) + 100;
		{
			std::vector<std::byte> bytes(size);
			for (std::size_t i = 0; i < size; ++i) { bytes[i] = at(i); }
			auto f = deluge::io::File::open("SAMPLES/A.WAV", DELUGE_FILE_WRITE_CREATE);
			std::ignore = f->write(bytes);
			std::ignore = f->close();
		}
		auto file = deluge::io::File::open("SAMPLES/A.WAV", DELUGE_FILE_READ);
		std::vector<std::byte> buffer(kBlock);
		deluge::storage::IndexedBlockReader reader{*file, buffer};
		expect(reader.blockBuffer().data()).to_equal(buffer.data());
		for (const uint32_t index : {2U, 0U, 1U}) {
			expect(reader.readBlock(index)).to_equal(Error::NONE);
			for (std::size_t i = 0; i < kBlock; i += 509) {
				expect(buffer[i]).to_equal(at((index * kBlock) + i));
			}
		}
		expect(reader.readBlock(3)).to_equal(Error::NONE);
		expect(buffer[99]).to_equal(at((3 * kBlock) + 99));
	});
});

CPPSPEC_SPEC(indexed_block_reader)
