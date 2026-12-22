# deluge.ui.l10n

The strings the UI shows, as the `deluge_ui_l10n` library: module `deluge.ui.l10n` (interface `src/ui/l10n.cppm`).

| partition | file | holds |
|---|---|---|
| `:id` | generated, `id.cppm` | `TextId`, one per catalog key; `kTextCount`; `ShortEntry` |
| `:catalog` | `catalog.cppm` | `Catalog`: a language's texts, read by `TextId` (`text`, `c_str`, `short_text`, `label`) |
| `:locale` | `locale.cppm`, `locale.cpp` | `Locale`; `kEnglish`; `current()` and `select()` |
| `:english_table` | generated, `english_table.cppm` | the English texts, offsets and short labels (not exported) |

`catalog/english.json` is the one list of strings: a key (the `TextId` enumerator) and its English text, or an object
with `text`, an optional `note` for translators and an optional `short` label (at most four characters) for a narrow
column. Its first key is `Empty`. `src/ui/l10n/generate.py` turns it into the two generated partitions, at configure
and build time, into the build tree; nothing generated is tracked. Ids are not saved anywhere, so a key may go anywhere in the file.

While `src/deluge/gui/l10n` is migrated, `catalog/legacy_names.json` gives each key its legacy enumerator, which
`TextId` also carries as an alias (`STRING_FOR_ERROR_SD_CARD = ErrorSdCard`), and `selected_slot()` backs the legacy
`l10n::chosenLanguage`. Both go in the migration's last wave, with `src/deluge/gui/l10n` itself.

Rules (`scripts/layers.toml`, library `ui-l10n`, held `clean = true`):
- Includes only `board_config.h`, for the tables' SDRAM placement; imports only the standard library.
- No mutable global but the selected locale, a function-local `constinit` static behind `current()`.
- Never names the domain: a name map (a param's, an effect's) lives in the UI and returns a `TextId`.
