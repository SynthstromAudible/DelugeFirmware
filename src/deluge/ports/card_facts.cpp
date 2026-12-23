#include "ui/scenes/bind/ports/card_facts.h"
#include "gui/ui/shell_slice_ops.h"
#include "model/sample/last_file_path_loaded.h"
#include "ports/card_facts.h"
#include "storage/browse/folder_import.h"
#include "storage/browse/sample_claim.h"
#include "storage/load/output_replacement.h"
#include "storage/load/song_loader.h"

#include "ui/scenes/bind/ports/card_facts.h"
import std;

using deluge::storage::browse::folderImport;
using deluge::storage::browse::sampleClaim;

using deluge::storage::load::anOutputMayBeReplaced;

namespace deluge::ports {
namespace {

class HostCardFacts final : public deluge::ui::scenes::bind::CardFacts {
public:
	[[nodiscard]] bool sample_load_in_flight() const override {
		return sampleClaim.explicitInFlight() || folderImport.inFlight() || gui::ui::shellSlicerBusy();
	}
	[[nodiscard]] bool output_may_be_replaced() const override { return anOutputMayBeReplaced(); }
	[[nodiscard]] std::string last_sample_path() const override { return deluge::model::lastFilePathLoaded(); }
	[[nodiscard]] bool song_loading() const override { return deluge::storage::load::songLoader.isLoadingSong(); }
};

} // namespace

const deluge::ui::scenes::bind::CardFacts& card_facts() {
	static const HostCardFacts facts;
	return facts;
}

} // namespace deluge::ports
