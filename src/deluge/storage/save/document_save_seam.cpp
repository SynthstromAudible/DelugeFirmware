#include "storage/save/document_save_seam.h"

namespace deluge::gui::save::seams {

namespace {
DocumentSaveCalls g_calls{};
} // namespace

void set_document_save_calls(const DocumentSaveCalls& calls) {
	g_calls = calls;
}

const DocumentSaveCalls& document_save_calls() {
	return g_calls;
}

} // namespace deluge::gui::save::seams
