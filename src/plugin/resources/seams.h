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

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

/// @file
/// @brief The host seams the resource provider builds through: who runs a build, where a file's samples come from,
/// and where a table's memory lives. The plugin gives a worker thread, the disk and the heap; the device (later) its
/// loader task, its card and its SDRAM.
namespace deluge::plugin::resources {

/// @brief Runs builds off the audio tier, one at a time, in the order given.
class JobRunner {
public:
	JobRunner() = default;
	virtual ~JobRunner() = default;
	JobRunner(const JobRunner&) = delete;
	JobRunner& operator=(const JobRunner&) = delete;
	JobRunner(JobRunner&&) = delete;
	JobRunner& operator=(JobRunner&&) = delete;
	/// @brief Runs @p job, later, on the runner's thread. Main thread.
	virtual void run(std::function<void()> job) = 0;
};

/// @brief A table file's samples. Called on the runner's thread.
class FileSource {
public:
	/// @brief A file's channel 0 and its cycle length.
	struct Samples {
		std::vector<float> samples; ///< About ±1.
		uint32_t cycle_size = 2048; ///< Samples per cycle.
	};
	FileSource() = default;
	virtual ~FileSource() = default;
	FileSource(const FileSource&) = delete;
	FileSource& operator=(const FileSource&) = delete;
	FileSource(FileSource&&) = delete;
	FileSource& operator=(FileSource&&) = delete;
	/// @return @p path 's samples, or nullopt when there is no such file or it is not one the source reads.
	[[nodiscard]] virtual std::optional<Samples> read(std::string_view path) = 0;
};

/// @brief A table's and a build's memory. Called on the main thread and on the runner's thread.
class Memory {
public:
	Memory() = default;
	virtual ~Memory() = default;
	Memory(const Memory&) = delete;
	Memory& operator=(const Memory&) = delete;
	Memory(Memory&&) = delete;
	Memory& operator=(Memory&&) = delete;
	/// @return @p bytes aligned to @p align, or null when there is none.
	[[nodiscard]] virtual void* allocate(std::size_t bytes, std::size_t align) = 0;
	/// @brief Returns @p p, which allocate() gave with @p align.
	virtual void free(void* p, std::size_t align) = 0;
};

} // namespace deluge::plugin::resources
