#include "bench/memory_check.h"
#include "bench/runtime_check.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <cppspec.hpp>

using deluge::bench::check_bounded_compare;
using deluge::bench::check_bytes_compare;
using deluge::bench::check_compare;
using deluge::bench::check_copy;
using deluge::bench::check_find;
using deluge::bench::check_length;
using deluge::bench::check_move;
using deluge::bench::check_set;
using deluge::bench::runtime_check;

namespace {

// Each routine below is broken in one way, so each check is seen to fail when its routine is wrong.

void* copy_one_short(void* dst, const void* src, std::size_t bytes) {
	auto* const d = static_cast<unsigned char*>(dst);
	const auto* const s = static_cast<const unsigned char*>(src);
	for (std::size_t i = 0; i + 1 < bytes; ++i) {
		d[i] = s[i];
	}
	return dst;
}

void* copy_one_past(void* dst, const void* src, std::size_t bytes) {
	auto* const d = static_cast<unsigned char*>(dst);
	const auto* const s = static_cast<const unsigned char*>(src);
	for (std::size_t i = 0; i <= bytes; ++i) {
		d[i] = s[i];
	}
	return dst;
}

/// Copies forwards whatever the overlap, as memcpy may: wrong when the destination starts inside the source.
void* move_forwards(void* dst, const void* src, std::size_t bytes) {
	auto* const d = static_cast<unsigned char*>(dst);
	const auto* const s = static_cast<const unsigned char*>(src);
	for (std::size_t i = 0; i < bytes; ++i) {
		d[i] = s[i];
	}
	return dst;
}

void* copy_returning_next(void* dst, const void* src, std::size_t bytes) {
	std::memcpy(dst, src, bytes);
	return static_cast<unsigned char*>(dst) + 1;
}

/// Writes the value's low seven bits only.
void* set_seven_bits(void* dst, int value, std::size_t bytes) {
	auto* const d = static_cast<unsigned char*>(dst);
	for (std::size_t i = 0; i < bytes; ++i) {
		d[i] = static_cast<unsigned char>(value & 0x7F);
	}
	return dst;
}

int compare_bytes_signed(const void* a, const void* b, std::size_t bytes) {
	const auto* const x = static_cast<const signed char*>(a);
	const auto* const y = static_cast<const signed char*>(b);
	for (std::size_t i = 0; i < bytes; ++i) {
		if (x[i] != y[i]) {
			return x[i] - y[i];
		}
	}
	return 0;
}

int compare_signed(const char* a, const char* b) {
	const auto* x = reinterpret_cast<const signed char*>(a);
	const auto* y = reinterpret_cast<const signed char*>(b);
	while (*x != 0 && *x == *y) {
		++x;
		++y;
	}
	return *x - *y;
}

/// Ignores its bound.
int compare_unbounded(const char* a, const char* b, std::size_t /*bytes*/) {
	return std::strcmp(a, b);
}

std::size_t length_plus_one(const char* text) {
	return std::strlen(text) + 1;
}

/// Compares each char, signed, with the int it is given, unconverted: misses every byte with its high bit set.
const char* find_unconverted(const char* text, int c) {
	for (;; ++text) {
		if (static_cast<int>(*text) == c) {
			return text;
		}
		if (*text == 0) {
			return nullptr;
		}
	}
}

const char* find_char(const char* text, int c) {
	return std::strchr(text, c);
}

std::vector<std::string>& lines() {
	static std::vector<std::string> out;
	return out;
}

void collect(std::string_view line) {
	lines().emplace_back(line);
}

} // namespace

describe memory_check(
    "The memory and string routine checks", $ {
	    context(
	        "on the host's C library", _ {
		        it(
		            "find no failures", _ {
			            expect(check_copy(&std::memcpy)).to_equal(0u);
			            expect(check_move(&std::memmove)).to_equal(0u);
			            expect(check_set(&std::memset)).to_equal(0u);
			            expect(check_bytes_compare(&std::memcmp)).to_equal(0u);
			            expect(check_compare(&std::strcmp)).to_equal(0u);
			            expect(check_bounded_compare(&std::strncmp)).to_equal(0u);
			            expect(check_length(&std::strlen)).to_equal(0u);
			            expect(check_find(&find_char)).to_equal(0u);
		            });
	        });

	    context(
	        "on a broken routine", _ {
		        it("count a copy one byte short", _ { expect(check_copy(&copy_one_short)).not_().to_equal(0u); });
		        it("count a copy one byte past its end", _ { expect(check_copy(&copy_one_past)).not_().to_equal(0u); });
		        it(
		            "count a copy returning the wrong pointer",
		            _ { expect(check_copy(&copy_returning_next)).not_().to_equal(0u); });
		        it(
		            "count a move that always copies forwards",
		            _ { expect(check_move(&move_forwards)).not_().to_equal(0u); });
		        it("count a fill of seven bits", _ { expect(check_set(&set_seven_bits)).not_().to_equal(0u); });
		        it(
		            "count a byte comparison of signed bytes",
		            _ { expect(check_bytes_compare(&compare_bytes_signed)).not_().to_equal(0u); });
		        it(
		            "count a string comparison of signed chars",
		            _ { expect(check_compare(&compare_signed)).not_().to_equal(0u); });
		        it(
		            "count a bounded comparison that ignores its bound",
		            _ { expect(check_bounded_compare(&compare_unbounded)).not_().to_equal(0u); });
		        it("count a length one too long", _ { expect(check_length(&length_plus_one)).not_().to_equal(0u); });
		        it(
		            "count a search that does not convert its byte",
		            _ { expect(check_find(&find_unconverted)).not_().to_equal(0u); });
	        });

	    context(
	        "the runtime self-check", _ {
		        it(
		            "prints no failures on the host's libraries", _ {
			            lines().clear();
			            runtime_check(&collect);
			            std::vector<std::string> failing;
			            for (const std::string& line : lines()) {
				            if (line.find("_failures=") != std::string::npos && !line.ends_with("=0x00000000")) {
					            failing.push_back(line);
				            }
			            }
#if defined(__i386__) && defined(__GLIBCXX__)
			            // libstdc++'s std::from_chars for double misrounds by an ulp on 32-bit x86, where it computes
			            // in the x87's extended precision and rounds twice: 2 of the sweep's doubles, whose shortest
			            // texts read back right everywhere else, x86-64's libstdc++ and libc++ included.
			            std::erase(failing, "BENCH-INFO rtcheck_sweep_f64_failures=0x00000002");
#endif
			            expect(lines().size()).to_be_greater_than(20u);
			            expect(failing).to_equal(std::vector<std::string>{});
		            });
	        });
    });

CPPSPEC_SPEC(memory_check)
