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
/// @brief deluge.instruments.classic.audio.ports: What the instrument's sources read the outside world through: the
/// sample playback port, the audio input port and ring, the live inputs and their pitch shifter, and the DX7 voice
/// port.
export module deluge.instruments.classic.audio.ports;

export import :audio_input;
export import :dx_voice;
export import :input_ring;
export import :live_inputs;
export import :pitch_shifter;
export import :sample_playback;
