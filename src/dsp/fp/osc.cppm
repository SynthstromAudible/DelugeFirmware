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
/// @brief deluge.dsp.fp.osc: the float oscillators: phase, band reads, BLEP and reset BLEP, the event oscillator, FM
/// pairs, grainlets, harmonic banks, quadrature and phase-modulated sines, saw and triangle bands and their quarter
/// sine, the table oscillator, TZFM and Z oscillators.
export module deluge.dsp.fp.osc;

export import :band_read;
export import :blep_oscillator;
export import :event_oscillator;
export import :fm_pair;
export import :grainlet;
export import :harmonic_bank;
export import :phase;
export import :quadrature_sine;
export import :quarter_sine;
export import :reset_blep;
export import :saw_bands;
export import :sine_pm;
export import :table_oscillator;
export import :tri_bands;
export import :tzfm_oscillator;
export import :z_oscillator;
