# Localization (legacy names)

The strings themselves live in `deluge.ui.l10n` (`src/ui/l10n`): add or change one in
`src/ui/l10n/catalog/english.json`, and nowhere else.

This folder builds `deluge_l10n`, which the app and the scenes (`src/ui/scenes`) link. Until the migration to
`src/ui/l10n` ends, it holds:

- the legacy names over that module: `String` (`TextId`, whose `STRING_FOR_*` enumerators are aliases), `get` and
  `getView`, `Language`, `built_in::english` and `chosenLanguage`, `shortForm` and `shortLabel`.

The names the UI shows for the domain's values (`param_names`, `effect_names`, `setting_names`, `error_messages`,
`message_text`) are maps to a `TextId` in `src/ui/scenes/services`.
