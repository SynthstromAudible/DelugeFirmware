#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/lane_write_scope.h"
#include "project/recorder.h"
#include "project/scale_settings.h"
#include "project/shared.h"
#include "project/song.h"
#include "project/unrecorded.h"
#include "support/printers/pitch_class_set_printer.h"
#include "support/printers/song_settings_printer.h"

#include <cppspec.hpp>

import std;
import deluge.music.core;
import deluge.project.transaction;

using deluge::music::PitchClassSet;
using deluge::project::CapturedStores;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::ScaleRecord;
using deluge::project::Shared;
using deluge::project::SongKey;

namespace {

/// @return A song in the new song's key (major on C), with no user scale, set outside any transaction.
deluge::project::Song song_in_c_major() {
	deluge::project::Song song;
	song.scale.key = deluge::project::new_song_key();
	return song;
}

/// @return @p key moved to root @p root, with the user scale @p bits.
Shared<SongKey> with_root(SongKey key, int16_t root, uint16_t bits) {
	key.key.root = root;
	key.user_scale = PitchClassSet::from_bits(bits);
	return Shared<SongKey>::make(std::move(key));
}

template <class S>
constexpr std::size_t kIndex = deluge::project::capture_detail::IndexOf<S, CapturedStores>::value;

} // namespace

// clang-format off
describe scale_record("the song's key as a captured record", ${
	it("reads the key as a copy that shares nothing with the live key", _ {
		deluge::project::Song song = song_in_c_major();
		const Shared<SongKey> version = song.song_key_version();
		expect(*version).to_equal(song.scale.song_key());
		{
			const LaneWriteScope fresh{LaneWrite::Fresh};
			song.write_song_key(deluge::project::kUnrecorded).key().root = 7;
		}
		expect(version->key.root).to_equal(int16_t{0});
	});

	it("puts a version back into the live key in place", _ {
		deluge::project::Song song = song_in_c_major();
		const Shared<SongKey> back = with_root(song.scale.song_key(), 5, 0b101);
		{
			const LaneWriteScope undo{LaneWrite::Undo};
			ScaleRecord::restore(song, std::monostate{}, back, {});
		}
		expect(song.scale.song_key()).to_equal(*back);
	});

	it("notes the key once per transaction, before its first write", _ {
		deluge::project::Song song = song_in_c_major();
		deluge::project::Transaction transaction{song};
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			song.write_song_key(transaction).key().root = 2;
			song.write_song_key(transaction).user_scale() = PitchClassSet::from_bits(0b11);
		}
		const deluge::project::CapturedVersions got = transaction.take();
		const auto& pairs = got.of<ScaleRecord>();
		expect(pairs.size()).to_equal(1UZ);
		expect(std::pair{pairs[0].before->key.root, pairs[0].after->key.root})
		    .to_equal(std::pair{int16_t{0}, int16_t{2}});
		expect(pairs[0].after->user_scale).to_equal(PitchClassSet::from_bits(0b11));
	});

	it("counts a write no transaction holds as an unheld record edit", _ {
		deluge::project::Song song = song_in_c_major();
		const uint32_t before = deluge::project::unheld_record_edits();
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			song.write_song_key(deluge::project::kUnrecorded).key().root = 4;
		}
		expect(deluge::project::unheld_record_edits()).to_equal(before + 1);
	});

	it("restores after the drums and before the clips' modes", _ {
		expect(std::pair{kIndex<ScaleRecord>, kIndex<deluge::project::ClipModeRecords>})
		    .to_equal(std::pair{kIndex<deluge::project::DrumRecords> + 1, kIndex<deluge::project::DrumRecords> + 2});
	});
});
// clang-format on

CPPSPEC_SPEC(scale_record)
