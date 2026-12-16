// base/string_format.h's intToString: the digits of every int32_t, the most negative included (main #5429). The ubsan
// tree runs it too, where a signed overflow in the formatting fails the spec.
#include "base/string_format.h"

#include <array>
#include <cstdint>
#include <limits>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

/// @brief @p number as intToString writes it, padded to @p min_digits.
std::string formatted(int32_t number, int32_t min_digits = 1) {
	std::array<char, 16> buffer{};
	intToString(number, buffer.data(), min_digits);
	return std::string{buffer.data()};
}

} // namespace

describe string_format_spec_body(
    "base/string_format.h intToString", $ {
	    it(
	        "writes zero, a negative number and a padded one", _ {
		        expect(formatted(0)).to_equal(std::string{"0"});
		        expect(formatted(-42)).to_equal(std::string{"-42"});
		        expect(formatted(7, 3)).to_equal(std::string{"007"});
		        expect(formatted(-7, 3)).to_equal(std::string{"-007"});
	        });
	    it(
	        "writes the largest and the most negative int32_t (main #5429)", _ {
		        expect(formatted(std::numeric_limits<int32_t>::max())).to_equal(std::string{"2147483647"});
		        expect(formatted(std::numeric_limits<int32_t>::min())).to_equal(std::string{"-2147483648"});
	        });
    });

DELUGE_SPEC(string_format_spec, string_format_spec_body)
