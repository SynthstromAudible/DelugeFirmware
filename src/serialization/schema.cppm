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
/// @brief deluge.serialization.schema: The schema: records described as data, walked to write or read a document
/// through a Writer or a Reader, with what each read reports and the schema lock's dump.
export module deluge.serialization.schema;

export import :codec;
export import :containers;
export import :descriptor;
export import :dump;
export import :extras;
export import :fields;
export import :function_ref;
export import :hex_bytes;
export import :lookup;
export import :plugin_node;
export import :raw_word;
export import :reader;
export import :report;
export import :scalars;
export import :traversal;
export import :typed_ops;
export import :walk_context;
export import :writer;
