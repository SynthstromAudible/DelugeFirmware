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

#include "storage/wave_table/float_table_cache_io.h"

#include "base/error.h"
#include "io/file.hpp"
#include "libdeluge/file_io.h"
#include "storage/wave_table/float_table.h"
#include "storage/wave_table/float_table_cache.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <tuple>

namespace deluge::storage {

namespace {

/// Bytes per card read or write: the record's samples go straight to and from the table's block, so a piece costs no
/// buffer, and larger reads are faster (1 MiB in 166 ms at 32 KiB, 127 ms at 512 KiB, on the A9).
constexpr std::size_t kPiece = 512 * 1024;

[[nodiscard]] std::string tmp_path_of(const std::string& path) {
	return path.substr(0, path.size() - 4) + ".TMP";
}

/// Reads exactly @p out's bytes in pieces; false on an error or a short read.
[[nodiscard]] bool read_exact(io::File& file, std::span<std::byte> out) {
	while (!out.empty()) {
		const auto got = file.read(out.first(std::min(out.size(), kPiece)));
		if (!got || got->empty()) {
			return false;
		}
		out = out.subspan(got->size());
	}
	return true;
}

/// Writes all of @p bytes in pieces; false on an error or a short write.
[[nodiscard]] bool write_all(io::File& file, std::span<const std::byte> bytes) {
	while (!bytes.empty()) {
		const auto wrote = file.write(bytes.first(std::min(bytes.size(), kPiece)));
		if (!wrote || *wrote == 0) {
			return false;
		}
		bytes = bytes.subspan(*wrote);
	}
	return true;
}

/// Writes @p table's record to @p tmp; false on any failure.
[[nodiscard]] bool write_record(const std::string& tmp, const CacheKey& key, const FloatTable& table) {
	auto file = io::File::open(tmp, DELUGE_FILE_WRITE_CREATE);
	if (!file) {
		return false;
	}
	std::array<std::byte, kCacheHeaderBytes> header{};
	encode_header(table.header(key), header);
	const bool written = write_all(*file, header) && write_all(*file, std::as_bytes(table.samples()));
	return file->close().has_value() && written;
}

} // namespace

std::expected<uint64_t, Error> hash_file_range(std::string_view path, uint32_t start, uint32_t length,
                                               std::span<std::byte> buffer) {
	auto file = io::File::open(path, DELUGE_FILE_READ);
	if (!file || !file->seek(start)) {
		return std::unexpected(Error::FILE_UNREADABLE);
	}
	SourceHash hash;
	while (length > 0) {
		const std::span<std::byte> part = buffer.first(std::min<std::size_t>(length, buffer.size()));
		const auto got = file->read(part);
		if (!got || got->size() != part.size()) {
			return std::unexpected(Error::FILE_UNREADABLE);
		}
		hash.update(part);
		length -= static_cast<uint32_t>(part.size());
	}
	return hash.value;
}

std::expected<void, CacheMiss> load_cached(std::string_view source_path, const CacheKey& want, FloatTable& table) {
	auto file = io::File::open(cache_path(source_path, want.kind), DELUGE_FILE_READ);
	if (!file) {
		return std::unexpected(CacheMiss::NO_FILE);
	}
	const auto size = file->size();
	if (!size) {
		return std::unexpected(CacheMiss::NO_FILE);
	}
	if (*size < kCacheHeaderBytes) {
		return std::unexpected(CacheMiss::SHORT);
	}
	std::array<std::byte, kCacheHeaderBytes> bytes{};
	if (!read_exact(*file, bytes)) {
		return std::unexpected(CacheMiss::SHORT);
	}
	const auto header = decode_header(bytes, want, *size);
	if (!header) {
		return std::unexpected(header.error());
	}
	const auto block = table.allocate_for(*header);
	if (!block) {
		return std::unexpected(CacheMiss::NO_MEMORY);
	}
	if (!read_exact(*file, std::as_writable_bytes(*block))) {
		table.discard();
		return std::unexpected(CacheMiss::SHORT);
	}
	table.commit(*header);
	return {};
}

Error store_cached(std::string_view source_path, const CacheKey& key, const FloatTable& table) {
	std::ignore = io::mkdir("DELUGE");
	std::ignore = io::mkdir(kCacheDir);
	const std::string path = cache_path(source_path, key.kind);
	const std::string tmp = tmp_path_of(path);
	if (!write_record(tmp, key, table)) {
		std::ignore = io::unlink(tmp);
		return Error::WRITE_FAIL;
	}
	std::ignore = io::unlink(path); // a FAT rename does not replace
	if (!io::rename(tmp, path)) {
		std::ignore = io::unlink(tmp);
		return Error::WRITE_FAIL;
	}
	return Error::NONE;
}

} // namespace deluge::storage
