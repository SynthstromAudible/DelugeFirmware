#include "app/composition.h"

#include "app/app.h"
#include "app/ui_host.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "ports/shell_guest_services.h"

namespace deluge::app {

App& application() {
	// Built on first use rather than at namespace scope: the shell it holds is another translation unit's global, and
	// the first use comes at boot or in a spec, long after every global is constructed. Only the UI tier reads it.
	PLACE_SDRAM_BSS static App app{deluge::app::ui_host().shell()};
	return app;
}

void compose() {
	deluge::gui::ui::wireShellGuestServices();
}

} // namespace deluge::app
