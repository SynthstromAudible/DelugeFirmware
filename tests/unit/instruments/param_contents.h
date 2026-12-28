// The values a song's or a preset's parameters hold, set apart from one another and listed, to check a file loads back
// with each as it was saved.
#pragma once
#include "modulation/params/param.h"
#include <cstdint>
#include <string>
#include <vector>

class ModelStackWithAutoParam;
class ModelStackWithThreeMainThings;
class ParamManager;
class Song;
enum class PatchSource : uint8_t;

namespace params = deluge::modulation::params;

namespace param_contents {
// A value for each parameter, unlike any other set from the same count and unlike any default.
int32_t distinct(uint32_t& next);
// Sets each parameter of each of a parameter manager's collections to a distinct value: its parameter sets, its
// routes' strengths and its MIDI CCs.
void setAll(ParamManager& manager, uint32_t& next);
// Everything a parameter manager holds, a line for each parameter: its value and its automation's nodes, leaving out a
// kind of collection. Saved, an automated parameter's value is the one a load gives it.
std::vector<std::string> contents(std::string const& owner, ParamManager& manager, bool saved,
                                  params::Kind skip = params::Kind::NONE);
// Everything the song's parameter managers hold, sorted: the song's, each clip's and each of a kit clip's rows'. The
// song's own parameters are listed at their own values, not as their automation plays: a song loads into session
// playback, which plays its own values, and only arrangement playback plays its automation.
std::vector<std::string> contents(Song& song, bool saved);
// Adds a route to a sound's patch cables.
void addRoute(ParamManager& manager, PatchSource source, int32_t param);
// Automates a parameter over a step of a clip, as the automation editor writes a pad's step.
void automate(ModelStackWithAutoParam* stack, int32_t value, int32_t pos);
// Automates every parameter of each of the stack's parameter manager's collections over length, with three nodes,
// a ramp into the second, each at values set apart from the others': each parameter of its parameter sets, but those
// nothing sets (a sound's volumes which only routes reach), each route and CCs 0 to 119. The song's tempo is given
// tempos, which its automation holds, in hundredths of a BPM; an output's own tempo, which nothing plays, is left.
void automateAll(ModelStackWithThreeMainThings* stack, uint32_t& next, int32_t length);
// The lines saved but not read, and read but not saved; empty if the two are the same.
std::string differences(std::vector<std::string> const& saved, std::vector<std::string> const& read);
} // namespace param_contents
