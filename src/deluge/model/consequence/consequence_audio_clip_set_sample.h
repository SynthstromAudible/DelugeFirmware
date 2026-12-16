/*
 * Copyright © 2019-2023 Synthstrom Audible Limited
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

#include "definitions_cxx.hpp"
#include "model/consequence/consequence.h"
#include "project/topology/ids.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

class AudioClip;

/// @brief An audio clip's sample record (its file, name and end) as it was, by the clip's id: undo puts it back and
///        keeps the one it replaced for the redo.
class ConsequenceAudioClipSetSample final : public Consequence {
public:
	/// @brief The record of @p clip's sample as it is now.
	explicit ConsequenceAudioClipSetSample(AudioClip& clip);
	/// @brief The record of a clip's sample as it was before a take the render finished.
	/// @param clip     The clip.
	/// @param filePath Its sample's file path then, or empty.
	/// @param name     Its name then.
	/// @param endPos   Its sample's end then, in samples.
	ConsequenceAudioClipSetSample(deluge::project::ClipId clip, std::string filePath, std::string name, uint64_t endPos)
	    : clip_(clip), filePathToRevertTo(std::move(filePath)), nameToRevertTo(std::move(name)),
	      endPosToRevertTo(endPos) {}
	/// @brief Swaps the clip's sample record with the one held; a clip the song no longer holds is left alone.
	Error revert(TimeType time, ModelStack* modelStack) override;
	/// @return Its own bytes and its two strings' heap storage.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + filePathToRevertTo.capacity() + nameToRevertTo.capacity();
	}
	/// @copydoc Consequence::filePathNeededForRevert
	[[nodiscard]] const std::string* filePathNeededForRevert() const override { return &filePathToRevertTo; }

private:
	deluge::project::ClipId clip_;
	std::string filePathToRevertTo{};
	/// The clip's name to swap back in: a clear empties it with the file path, and an undo restores both.
	std::string nameToRevertTo{};
	uint64_t endPosToRevertTo = 0;
};
