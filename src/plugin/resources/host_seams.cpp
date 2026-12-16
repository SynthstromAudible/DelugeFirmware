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
#include "plugin/resources/host_seams.h"

#include "plugin/resources/seams.h"
#include "plugin/resources/wav_reader.h"

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <mutex>
#include <new>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace deluge::plugin::resources {

ThreadRunner::~ThreadRunner() {
	{
		const std::scoped_lock lock{mutex_};
		stopping_ = true;
		jobs_.clear();
	}
	wake_.notify_one();
	if (worker_.joinable()) {
		worker_.join();
	}
}

void ThreadRunner::run(std::function<void()> job) {
	{
		const std::scoped_lock lock{mutex_};
		if (stopping_) {
			return;
		}
		jobs_.push_back(std::move(job));
		if (!worker_.joinable()) {
			worker_ = std::thread{[this] { loop(); }};
		}
	}
	wake_.notify_one();
}

void ThreadRunner::loop() {
	for (;;) {
		std::function<void()> job;
		{
			std::unique_lock lock{mutex_};
			wake_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
			if (stopping_) {
				return;
			}
			job = std::move(jobs_.front());
			jobs_.pop_front();
		}
		job();
	}
}

std::filesystem::path DiskFiles::default_root() {
	for (const char* name : {"DELUGE_WAVETABLES", "HOME", "USERPROFILE"}) {
		// NOLINTNEXTLINE(concurrency-mt-unsafe): read once, on the main thread, before the worker starts
		if (const char* value = std::getenv(name); value != nullptr && *value != '\0') {
			return value;
		}
	}
	return std::filesystem::current_path();
}

std::optional<FileSource::Samples> DiskFiles::read(std::string_view path) {
	std::filesystem::path p{path};
	if (p.is_relative()) {
		p = root_ / p;
	}
	std::error_code error;
	const auto size = std::filesystem::file_size(p, error);
	if (error || size == 0 || size > kMaxBytes) {
		return std::nullopt;
	}
	std::ifstream in{p, std::ios::binary};
	if (!in) {
		return std::nullopt;
	}
	std::vector<std::byte> bytes(static_cast<std::size_t>(size));
	in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())); // NOLINT
	if (in.gcount() != static_cast<std::streamsize>(bytes.size())) {
		return std::nullopt;
	}
	return read_wav(bytes);
}

void* HeapMemory::allocate(std::size_t bytes, std::size_t align) {
	return ::operator new(bytes, std::align_val_t{align}, std::nothrow);
}

void HeapMemory::free(void* p, std::size_t align) {
	::operator delete(p, std::align_val_t{align});
}

} // namespace deluge::plugin::resources
