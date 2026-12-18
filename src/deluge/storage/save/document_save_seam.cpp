#include "storage/save/document_save_seam.h"

namespace deluge::storage::save::seams {

namespace {
DocumentSaveCalls g_calls{};
} // namespace

void set_document_save_calls(const DocumentSaveCalls& calls) {
	g_calls = calls;
}

const DocumentSaveCalls& document_save_calls() {
	return g_calls;
}

} // namespace deluge::storage::save::seams
