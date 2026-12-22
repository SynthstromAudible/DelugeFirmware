module deluge.ui.l10n;

namespace deluge::ui::l10n {

const Locale*& selected_slot() {
	static constinit const Locale* selected = &kEnglish;
	return selected;
}

const Locale& current() {
	return *selected_slot();
}

void select(const Locale& locale) {
	selected_slot() = &locale;
}

} // namespace deluge::ui::l10n
