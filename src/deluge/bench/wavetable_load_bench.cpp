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

#include "bench/wavetable_load_bench.h"

#include "bench/bench_log.h"
#include "io/file.hpp"
#include "runtime/app_loop.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/storage_manager.h"
#include "storage/wave_table/float_table_cache.h"
#include "storage/wave_table/float_wave_table.h"

import std.compat;

using namespace deluge::log::literals;
using deluge::bench::bench_log;

namespace deluge::bench {

namespace {

namespace wt = dsp::fp::wavetable;
using runtime::appLoop;
using runtime::Micros;
using runtime::nowUs;

constexpr std::string_view kSource = "DELUGE/WTCACHE/BENCH.WAV";
constexpr uint32_t kCycles = 256;
constexpr uint32_t kCycle = 2048;
constexpr Micros kSettle = 3'000'000;
constexpr Micros kTick = 100'000;

bool done = false;
int32_t failures = 0;

void fail(const char* what) {
	bench_log::warn("WT-LOAD-FAIL what={what}"_f, deluge::site::capped<48>(what));
	failures++;
}

template <class T>
void put(std::byte*& at, T value) {
	std::memcpy(at, &value, sizeof(T));
	at += sizeof(T);
}

/// Writes the source WAV: RIFF, fmt (PCM, mono, 44.1 kHz, 16-bit), a Serum clm chunk naming the 2048-sample cycle,
/// and the data, a cycle at a time.
[[nodiscard]] bool write_source() {
	std::ignore = io::mkdir("DELUGE");
	std::ignore = io::mkdir(storage::kCacheDir);
	auto file = io::File::open(kSource, DELUGE_FILE_WRITE_CREATE);
	if (!file) {
		return false;
	}
	constexpr std::string_view kClm = "<!>2048 10000000 wavetable (bench)";
	constexpr uint32_t kClmBytes = (kClm.size() + 1) & ~1U;
	constexpr uint32_t kDataBytes = kCycles * kCycle * 2;
	constexpr uint32_t kJunkBytes = 40000; // puts the audio past the first cluster, at any cluster size
	std::array<std::byte, 128> header{};
	std::byte* at = header.data();
	std::memcpy(at, "RIFF", 4);
	at += 4;
	put<uint32_t>(at, 4 + (8 + 16) + (8 + kClmBytes) + (8 + kJunkBytes) + (8 + kDataBytes));
	std::memcpy(at, "WAVEfmt ", 8);
	at += 8;
	put<uint32_t>(at, 16);
	put<uint16_t>(at, 1);
	put<uint16_t>(at, 1);
	put<uint32_t>(at, 44100);
	put<uint32_t>(at, 44100 * 2);
	put<uint16_t>(at, 2);
	put<uint16_t>(at, 16);
	std::memcpy(at, "clm ", 4);
	at += 4;
	put<uint32_t>(at, kClm.size());
	std::memcpy(at, kClm.data(), kClm.size());
	at += kClmBytes;
	std::memcpy(at, "JUNK", 4);
	at += 4;
	put<uint32_t>(at, kJunkBytes);
	if (!file->write(std::span{header}.first(static_cast<std::size_t>(at - header.data())))) {
		return false;
	}
	const std::array<std::byte, 1000> junk{};
	for (uint32_t done = 0; done < kJunkBytes; done += junk.size()) {
		if (!file->write(junk)) {
			return false;
		}
	}
	at = header.data();
	std::memcpy(at, "data", 4);
	at += 4;
	put<uint32_t>(at, kDataBytes);
	if (!file->write(std::span{header}.first(8))) {
		return false;
	}
	std::array<int16_t, kCycle> cycle{};
	for (uint32_t j = 0; j < kCycles; ++j) {
		const double a = static_cast<double>(j) / (kCycles - 1);
		for (uint32_t n = 0; n < kCycle; ++n) {
			const double x = static_cast<double>(n) / kCycle;
			const double y = ((1.0 - a) * std::sin(2.0 * std::numbers::pi * x)) + (a * ((2.0 * x) - 1.0));
			cycle[n] = static_cast<int16_t>(std::lround(0.9 * 32767.0 * y));
		}
		if (!file->write(std::as_bytes(std::span{cycle}))) {
			return false;
		}
	}
	return file->close().has_value();
}

/// Loads the source as @p kind: the file, or null on a failure (printed).
[[nodiscard]] storage::FloatWaveTable* load(wt::Kind kind, const char* pass) {
	std::string path{kSource};
	Error error = Error::NONE;
	const Micros t = nowUs();
	AudioFile* file =
	    audioFileManager.getAudioFileFromFilename(path, true, &error, storage::float_file_type(kind), true);
	const Micros total = nowUs() - t;
	auto* table = static_cast<storage::FloatWaveTable*>(file);
	if (table != nullptr) {
		table->addReason(); // held while the check uses it: an unleased table may be evicted by the next load
	}
	const char* kind_name = kind == wt::Kind::PLAIN ? "plain" : "rotating";
	if (table == nullptr) {
		bench_log::warn("WT-LOAD kind={kind} pass={pass} ok={ok} error={error} total_us={total_us}"_f,
		                deluge::site::capped<16>(kind_name), deluge::site::capped<16>(pass), 0, static_cast<int>(error),
		                static_cast<unsigned>(total));
		return nullptr;
	}
	// Frame 0 of band 0 is the source's first cycle, a sine: positive a quarter in, negative three quarters in (a
	// build from the wrong bytes, the JUNK chunk's zeros, is silent).
	const int16_t* row = table->view().samples;
	if (!(row[kCycle / 4] > 16000 && row[3 * kCycle / 4] < -16000)) {
		fail("frame-0-not-the-source");
	}
	const storage::FloatWaveTable::LoadTimes& times = table->load_times();
	bench_log::info(
	    "WT-LOAD kind={kind} pass={pass} ok={ok} note={note} frames={frames} total_us={total_us} hash_us={hash_us} "
	    "read_us={read_us} build_us={build_us} store_us={store_us}"_f,
	    deluge::site::capped<16>(kind_name), deluge::site::capped<16>(pass), 1, static_cast<int>(table->load_note()),
	    static_cast<unsigned>(table->view().frames), static_cast<unsigned>(total), static_cast<unsigned>(times.hash_us),
	    static_cast<unsigned>(times.read_us), static_cast<unsigned>(times.build_us),
	    static_cast<unsigned>(times.store_us));
	return table;
}

void run() {
	bench_log::info("WT-LOAD-BEGIN source={source}"_f, kSource);
	if (!write_source()) {
		fail("write-source");
	}
	std::array<storage::FloatWaveTable*, 2> resident{};
	for (const wt::Kind kind : {wt::Kind::PLAIN, wt::Kind::ROTATING}) {
		std::ignore = io::unlink(storage::cache_path(kSource, kind));
		storage::FloatWaveTable* built = load(kind, "miss");
		if (built == nullptr || built->load_note() != storage::FloatTable::LoadNote::BUILT) {
			fail("miss-not-built");
		}
		if (built != nullptr) {
			built->removeReason("WTB1");
			audioFileManager.deleteUnusedAudioFileFromMemoryIndexUnknown(*built);
		}
		storage::FloatWaveTable* cached = load(kind, "hit");
		if (cached == nullptr || cached->load_note() != storage::FloatTable::LoadNote::FROM_CACHE) {
			fail("hit-not-from-cache");
		}
		resident[kind == wt::Kind::PLAIN ? 0 : 1] = cached;
	}
	const bool distinct = resident[0] != nullptr && resident[1] != nullptr && resident[0] != resident[1]
	                      && resident[0]->view().samples != resident[1]->view().samples;
	bench_log::info("WT-LOAD-BOTH distinct={distinct}"_f, distinct ? 1 : 0);
	if (!distinct) {
		fail("both-kinds");
	}
	for (storage::FloatWaveTable* t : resident) {
		if (t != nullptr) {
			t->removeReason("WTB2");
			audioFileManager.deleteUnusedAudioFileFromMemoryIndexUnknown(*t);
		}
	}
	for (const wt::Kind kind : {wt::Kind::PLAIN, wt::Kind::ROTATING}) {
		std::ignore = io::unlink(storage::cache_path(kSource, kind));
	}
	std::ignore = io::unlink(kSource);
	bench_log::info("WT-LOAD-DONE failures={failures}"_f, static_cast<int>(failures));
}

void step() {
	if (done || !isCardReady() || nowUs() < kSettle) {
		return;
	}
	done = true;
	run();
}

} // namespace

void registerWavetableLoadBench() {
	appLoop.add("wavetable load bench", &step, kTick, 0);
}

} // namespace deluge::bench
