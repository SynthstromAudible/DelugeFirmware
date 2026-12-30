#include "ui/scenes/services/source_names.h"

import deluge.ui.l10n.id;
import deluge.instruments.classic.patch;

namespace deluge::ui::scenes::services {

using deluge::instruments::classic::patch::PatchSource;
using deluge::ui::l10n::TextId;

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

deluge::ui::l10n::TextId source_display_string(PatchSource source) {
	switch (source) {
	case PatchSource::LfoGlobal1:
		return TextId::PatchSourceLfoGlobal1;
	case PatchSource::LfoGlobal2:
		return TextId::PatchSourceLfoGlobal2;
	case PatchSource::LfoLocal1:
		return TextId::PatchSourceLfoLocal1;
	case PatchSource::LfoLocal2:
		return TextId::PatchSourceLfoLocal2;
	case PatchSource::Envelope0:
		return TextId::PatchSourceEnvelope0;
	case PatchSource::Envelope1:
		return TextId::PatchSourceEnvelope1;
	case PatchSource::Envelope2:
		return TextId::PatchSourceEnvelope2;
	case PatchSource::Envelope3:
		return TextId::PatchSourceEnvelope3;
	case PatchSource::Velocity:
		return TextId::PatchSourceVelocity;
	case PatchSource::Note:
		return TextId::PatchSourceNote;
	case PatchSource::Sidechain:
		return TextId::PatchSourceSidechain;
	case PatchSource::Random:
		return TextId::PatchSourceRandom;
	case PatchSource::Aftertouch:
		return TextId::PatchSourceAftertouch;
	case PatchSource::X:
		return TextId::PatchSourceX;
	case PatchSource::Y:
		return TextId::PatchSourceY;
	default:
		return TextId::PatchSourceUnknown;
	}
}

} // namespace deluge::ui::scenes::services
