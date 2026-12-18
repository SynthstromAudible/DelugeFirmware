#include "ui/scenes/profile.h"

#include "ui/scenes/l10n_bridge.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"

namespace deluge::ui::scenes {

const ui::shell::BoardProfile& deluge_profile() {
	static const ui::shell::BoardProfile profile = [] {
		ui::shell::BoardProfile p = ui::shell::deluge_profile();
		p.text = text_lookup;
		p.error_text = error_lookup;
		return p;
	}();
	return profile;
}

} // namespace deluge::ui::scenes
