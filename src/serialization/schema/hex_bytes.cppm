/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief Byte arrays as hex text, two upper-case digits a byte: the song file's hex-bytes attributes, and a field
/// codec that writes and reads a byte array member so.
export module deluge.serialization.schema:hex_bytes;

import std.compat;
import :descriptor;
import :reader;
import :report;
import :typed_ops;
import :walk_context;
import :writer;

export namespace deluge::serialization::schema {

/// @brief A byte type hex text holds.
template <typename B>
concept hex_byte = std::same_as<B, int8_t> || std::same_as<B, uint8_t>;

/// @brief @p bytes as hex text.
/// @param bytes The bytes.
/// @return Two upper-case digits a byte.
template <hex_byte B>
[[nodiscard]] std::string hex_text(std::span<const B> bytes) {
	constexpr std::string_view kDigits = "0123456789ABCDEF";
	std::string text;
	text.reserve(2 * bytes.size());
	for (const B byte : bytes) {
		const auto u = static_cast<uint8_t>(byte);
		text.push_back(kDigits[u >> 4]);
		text.push_back(kDigits[u & 0xF]);
	}
	return text;
}

/// @brief Read hex text (with or without `0x`) into @p bytes; bytes it lacks keep their value.
/// @param digits The text.
/// @param bytes  The bytes read into.
/// @return False when a digit is not hex (the bytes before it are read).
template <hex_byte B>
[[nodiscard]] bool read_hex_text(std::string_view digits, std::span<B> bytes) {
	if (digits.starts_with("0x") || digits.starts_with("0X")) {
		digits.remove_prefix(2);
	}
	const auto nibble = [](char c) -> std::optional<uint8_t> {
		if (c >= '0' && c <= '9') {
			return static_cast<uint8_t>(c - '0');
		}
		if (c >= 'A' && c <= 'F') {
			return static_cast<uint8_t>(c - 'A' + 10);
		}
		if (c >= 'a' && c <= 'f') {
			return static_cast<uint8_t>(c - 'a' + 10);
		}
		return std::nullopt;
	};
	for (std::size_t i = 0; i < bytes.size() && 2 * i + 1 < digits.size(); ++i) {
		const std::optional<uint8_t> high = nibble(digits[2 * i]);
		const std::optional<uint8_t> low = nibble(digits[2 * i + 1]);
		if (!high || !low) {
			return false;
		}
		bytes[i] = static_cast<B>(static_cast<uint8_t>(*high << 4 | *low));
	}
	return true;
}

} // namespace deluge::serialization::schema

namespace deluge::serialization::schema::detail {

template <hex_byte B, std::size_t N>
void write_hex_bytes(const std::array<B, N>& bytes, const ScalarRule& /*rule*/, Writer& out) {
	out.text(hex_text(std::span<const B>{bytes}));
}

template <hex_byte B, std::size_t N>
std::expected<void, LoadError::Kind> read_hex_bytes(std::array<B, N>& bytes, const ScalarRule& /*rule*/, Reader& in,
                                                    WalkContext& /*context*/) {
	const std::optional<std::string> text = in.text();
	if (!text || text->size() != 2 * N || !read_hex_text(*text, std::span<B>{bytes})) {
		return std::unexpected(LoadError::Kind::WrongType);
	}
	return {};
}

template <typename Bytes>
struct HexCodec;

template <hex_byte B, std::size_t N>
struct HexCodec<std::array<B, N>> {
	static constexpr ScalarCodec kCodec = scalar_codec_of<&write_hex_bytes<B, N>, &read_hex_bytes<B, N>>("hex");
};

} // namespace deluge::serialization::schema::detail

export namespace deluge::serialization::schema {

/// @brief The codec of a byte array member (`std::array<B, N>`): hex text of exactly 2N digits. Its form is `hex`.
template <typename Bytes>
inline constexpr ScalarCodec kHexBytes = detail::HexCodec<Bytes>::kCodec;

/// @brief The rule of an @p N byte array: its byte count, which the schema lock records.
template <std::size_t N>
inline constexpr ScalarRule kHexBytesRule{.min = N, .max = N};

} // namespace deluge::serialization::schema
