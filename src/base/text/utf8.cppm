/// @file
/// @brief Well-formed UTF-8, strictly: the rule Rust's core::str::from_utf8 applies.

export module deluge.base.text.utf8;

import std;

export namespace deluge::base::text {

/// @brief Whether @p text is well-formed UTF-8.
///
/// Strict, in the Unicode Table 3-7 sense: an overlong encoding, a surrogate (U+D800..U+DFFF), a code point above
/// U+10FFFF, a truncated sequence and a stray continuation byte are all rejected. That is deliberately the rule Rust's
/// `core::str::from_utf8` applies, because the async audio loader's admission check has to agree with the Rust side
/// about which paths it will accept, or it asks for loads that are refused forever.
///
/// A FAT long filename is UCS-2 on the card, so the byte string a path arrives as need not be valid UTF-8.
///
/// @param text The bytes to check (not required to be NUL-terminated).
/// @return true if every byte sequence in @p text is well-formed UTF-8 (vacuously true when empty).
[[nodiscard]] constexpr bool is_valid_utf8(std::string_view text) {
	const auto byte = [text](std::size_t i) { return static_cast<unsigned char>(text[i]); };
	std::size_t i = 0;
	while (i < text.size()) {
		const unsigned char lead = byte(i);
		// The lead byte fixes the sequence length and, in four cases, narrows the range its first trailing byte may
		// take: that rejects an overlong encoding (0xE0, 0xF0), a surrogate (0xED) and a code point past U+10FFFF
		// (0xF4) without decoding. Every other trailing byte is 10xxxxxx.
		std::size_t length = 0;
		unsigned char first_low = 0x80U;
		unsigned char first_high = 0xBFU;
		if (lead < 0x80U) {
			length = 1;
		}
		else if (lead >= 0xC2U && lead <= 0xDFU) {
			length = 2; // 0xC0 and 0xC1 could only encode an overlong ASCII byte
		}
		else if (lead == 0xE0U) {
			length = 3;
			first_low = 0xA0U;
		}
		else if (lead == 0xEDU) {
			length = 3;
			first_high = 0x9FU;
		}
		else if (lead >= 0xE1U && lead <= 0xEFU) {
			length = 3;
		}
		else if (lead == 0xF0U) {
			length = 4;
			first_low = 0x90U;
		}
		else if (lead == 0xF4U) {
			length = 4;
			first_high = 0x8FU;
		}
		else if (lead >= 0xF1U && lead <= 0xF3U) {
			length = 4;
		}
		else {
			return false; // a stray continuation byte, or a lead byte no sequence starts with
		}
		if (i + length > text.size()) {
			return false;
		}
		if (length > 1 && (byte(i + 1) < first_low || byte(i + 1) > first_high)) {
			return false;
		}
		for (std::size_t trailing = 2; trailing < length; ++trailing) {
			if ((byte(i + trailing) & 0xC0U) != 0x80U) {
				return false;
			}
		}
		i += length;
	}
	return true;
}

} // namespace deluge::base::text
