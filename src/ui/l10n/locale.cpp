module deluge.ui.l10n;

namespace deluge::ui::l10n {

namespace {
/// @brief Where the locale in use is held: `kEnglish` until `select` names another.
const Locale*& selected() {
	static constinit const Locale* locale = &kEnglish;
	return locale;
}
} // namespace

const Locale& current() {
	return *selected();
}

void select(const Locale& locale) {
	selected() = &locale;
}

} // namespace deluge::ui::l10n
