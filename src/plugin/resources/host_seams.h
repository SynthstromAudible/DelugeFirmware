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
#pragma once

#include "plugin/resources/seams.h"

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>

/// @file
/// @brief The desktop's seams: one worker thread, files from disk, and the heap. Not built for the device.
namespace deluge::plugin::resources {

/// @brief One worker thread, started on the first job, running jobs in order; destroying it drops the jobs not yet
/// started and waits for the one running.
class ThreadRunner final : public JobRunner {
public:
	ThreadRunner() = default;
	~ThreadRunner() override;
	ThreadRunner(const ThreadRunner&) = delete;
	ThreadRunner& operator=(const ThreadRunner&) = delete;
	ThreadRunner(ThreadRunner&&) = delete;
	ThreadRunner& operator=(ThreadRunner&&) = delete;

	void run(std::function<void()> job) override;

private:
	void loop();

	std::mutex mutex_;
	std::condition_variable wake_;
	std::deque<std::function<void()>> jobs_;
	bool stopping_ = false;
	std::thread worker_;
};

/// @brief WAV files from disk, a relative path resolved against a root.
class DiskFiles final : public FileSource {
public:
	/// @brief The largest file read: 64 MiB.
	static constexpr std::size_t kMaxBytes = std::size_t{64} << 20;

	explicit DiskFiles(std::filesystem::path root) : root_{std::move(root)} {}
	/// @return The root a relative path resolves against: $DELUGE_WAVETABLES, else $HOME, else the working directory.
	[[nodiscard]] static std::filesystem::path default_root();

	[[nodiscard]] std::optional<Samples> read(std::string_view path) override;

private:
	std::filesystem::path root_;
};

/// @brief A module's one shared @p T, reference-counted across a CLAP entry's init and deinit: a host and a wrapper
/// may each call them, so the first init makes it and only the last deinit destroys it.
template <class T>
class SharedOnce {
public:
	/// @return The one T, made on the first call.
	[[nodiscard]] T* acquire() {
		const std::scoped_lock lock{mutex_};
		if (users_++ == 0) {
			value_.emplace();
		}
		return &*value_;
	}
	/// @brief Drops one user; the last runs @p before_destroy, then destroys the T. An unmatched call does nothing.
	template <class F>
	void release(F before_destroy) {
		const std::scoped_lock lock{mutex_};
		if (users_ == 0 || --users_ != 0) {
			return;
		}
		before_destroy();
		value_.reset();
	}

private:
	std::mutex mutex_;
	std::size_t users_ = 0;
	std::optional<T> value_;
};

/// @brief The C++ heap.
class HeapMemory final : public Memory {
public:
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align) override;
	void free(void* p, std::size_t align) override;
};

} // namespace deluge::plugin::resources
