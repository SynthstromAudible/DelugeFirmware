#include "serialization/sink.h"
#include "serialization/source.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using deluge::serialization::StringSink;
using deluge::serialization::TextSource;

namespace {
/// Every chunk @p source hands, up to and including the empty one that ends it.
std::vector<std::string> chunks_of(TextSource& source) {
	std::vector<std::string> chunks;
	while (true) {
		const std::string_view chunk = source.next();
		chunks.emplace_back(chunk);
		if (chunk.empty()) {
			return chunks;
		}
	}
}
} // namespace

// clang-format off
describe source_sink("a chunked source and a sink", ${
	it("hands the text in chunks of its size, the last shorter", _ {
		TextSource source{"abcdefg", 3};
		expect(chunks_of(source)).to_equal(std::vector<std::string>{"abc", "def", "g", ""});
	});

	it("hands the whole text at once by default", _ {
		TextSource source{"abcdefg"};
		expect(chunks_of(source)).to_equal(std::vector<std::string>{"abcdefg", ""});
	});

	it("treats a chunk of 0 as 1", _ {
		TextSource source{"ab", 0};
		expect(chunks_of(source)).to_equal(std::vector<std::string>{"a", "b", ""});
	});

	it("collects what is written", _ {
		StringSink sink;
		sink.write("ab");
		sink.write("c");
		expect(std::move(sink).take()).to_equal(std::string{"abc"});
	});
});
// clang-format on

DELUGE_SPEC(source_sink_spec, source_sink)
