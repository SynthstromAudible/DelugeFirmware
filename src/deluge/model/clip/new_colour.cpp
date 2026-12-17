#include "model/clip/new_colour.h"

#include "model/clip/clip.h"
#include "model/song/song.h"
#include "project/colour_key.h"
#include "project/topology/ids.h"
#include <cstdint>

int16_t new_clip_colour(const Song& song, const Clip& clip) {
	using namespace deluge::project;
	return colour_offset_for(song.colour_seed(), ClipColourKey{ClipId{clip.id()}}, kClipColourMax);
}
