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

#include "model/consequence/consequence.h"
#include <string>

class AudioClip;

class ConsequenceAudioClipSetSample final : public Consequence {
public:
	ConsequenceAudioClipSetSample(AudioClip* newClip);
	Error revert(TimeType time, ModelStack* modelStack) override;
	/// @return Its own bytes and its two strings' heap storage.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + filePathToRevertTo.capacity() + nameToRevertTo.capacity();
	}
	/// @copydoc Consequence::filePathNeededForRevert
	[[nodiscard]] const std::string* filePathNeededForRevert() const override { return &filePathToRevertTo; }

	AudioClip* clip;
	std::string filePathToRevertTo{};
	/// The clip's name to swap back in: a clear empties it with the file path, and an undo restores both.
	std::string nameToRevertTo{};
	uint64_t endPosToRevertTo;
};
