#include "mock_song.h"

Song testSong;

Song* currentSong = &testSong;

#include "model/clip/clip_writes.h"

namespace deluge::model::clip_writes {
// The cull records its removal; the mock song keeps no records.
void adopt(::Song& /*song*/, ::Clip& /*clip*/) {
}
} // namespace deluge::model::clip_writes
