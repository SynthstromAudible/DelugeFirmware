#include "ui/scenes/services/source_names.h"
#include "gui/l10n/strings.h"
#include "synth/modulation/patch_source.h"

namespace deluge::ui::scenes::services {

using deluge::l10n::String;
using deluge::synth::PatchSource;

const char* source_short_name(PatchSource source) {
	switch (source) {
	case PatchSource::LfoGlobal1:
		return "lfo1";
	case PatchSource::LfoGlobal2:
		return "lfo3";
	case PatchSource::LfoLocal1:
		return "lfo2";
	case PatchSource::LfoLocal2:
		return "lfo4";
	case PatchSource::Envelope0:
		return "env1";
	case PatchSource::Envelope1:
		return "env2";
	case PatchSource::Envelope2:
		return "env3";
	case PatchSource::Envelope3:
		return "env4";
	case PatchSource::Velocity:
		return "velo";
	case PatchSource::Note:
		return "note";
	case PatchSource::Sidechain:
		return "side";
	case PatchSource::Random:
		return "rand";
	case PatchSource::Aftertouch:
		return "pres";
	case PatchSource::X:
		return "mpeX";
	case PatchSource::Y:
		return "mpeY";
	default:
		return "----";
	}
}

deluge::l10n::String source_display_string(PatchSource source) {
	switch (source) {
	case PatchSource::LfoGlobal1:
		return String::STRING_FOR_PATCH_SOURCE_LFO_GLOBAL_1;
	case PatchSource::LfoGlobal2:
		return String::STRING_FOR_PATCH_SOURCE_LFO_GLOBAL_2;
	case PatchSource::LfoLocal1:
		return String::STRING_FOR_PATCH_SOURCE_LFO_LOCAL_1;
	case PatchSource::LfoLocal2:
		return String::STRING_FOR_PATCH_SOURCE_LFO_LOCAL_2;
	case PatchSource::Envelope0:
		return String::STRING_FOR_PATCH_SOURCE_ENVELOPE_0;
	case PatchSource::Envelope1:
		return String::STRING_FOR_PATCH_SOURCE_ENVELOPE_1;
	case PatchSource::Envelope2:
		return String::STRING_FOR_PATCH_SOURCE_ENVELOPE_2;
	case PatchSource::Envelope3:
		return String::STRING_FOR_PATCH_SOURCE_ENVELOPE_3;
	case PatchSource::Velocity:
		return String::STRING_FOR_PATCH_SOURCE_VELOCITY;
	case PatchSource::Note:
		return String::STRING_FOR_PATCH_SOURCE_NOTE;
	case PatchSource::Sidechain:
		return String::STRING_FOR_PATCH_SOURCE_SIDECHAIN;
	case PatchSource::Random:
		return String::STRING_FOR_PATCH_SOURCE_RANDOM;
	case PatchSource::Aftertouch:
		return String::STRING_FOR_PATCH_SOURCE_AFTERTOUCH;
	case PatchSource::X:
		return String::STRING_FOR_PATCH_SOURCE_X;
	case PatchSource::Y:
		return String::STRING_FOR_PATCH_SOURCE_Y;
	default:
		return String::STRING_FOR_PATCH_SOURCE_UNKNOWN;
	}
}

} // namespace deluge::ui::scenes::services
