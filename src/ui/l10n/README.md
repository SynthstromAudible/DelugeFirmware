# deluge.ui.l10n

The strings the UI shows, as the `deluge_ui_l10n` library: module `deluge.ui.l10n` (interface `src/ui/l10n.cppm`),
which re-exports the id module `deluge.ui.l10n.id`.

| unit | file | holds |
|---|---|---|
| `deluge.ui.l10n.id` | generated, `id.cppm` | `TextId`, one per catalog key; `kTextCount`; `ShortEntry` |
| `:catalog` | `catalog.cppm` | `Catalog`: a language's texts, read by `TextId` (`text`, `c_str`, `short_text`, `label`) |
| `:locale` | `locale.cppm`, `locale.cpp` | `Locale`; `kEnglish`; `current()` and `select()` |
| implementation unit | generated english_table.cpp, in the build tree | the English texts, offsets and short labels, and `kEnglish` over them |

A file that only names ids imports `deluge.ui.l10n.id`. No interface unit holds a text, so a text edit rebuilds
the generated english_table.cpp alone; an added, removed or renamed key changes `id.cppm`, and what imports it rebuilds. An id past
the last (a number cast to `TextId`) reads as `Empty`.

`catalog/english.json` is the one list of strings: a key (the `TextId` enumerator) and its English text, or an object
with `text`, an optional `note` for translators and an optional `short` label (at most four characters) for a narrow
column. Its first key is `Empty`. `src/ui/l10n/generate.py` turns it into the two generated files, at configure
and build time, into the build tree; nothing generated is tracked. Ids are not saved anywhere, so a key may go anywhere in the file.

`catalog/legacy_names.json` gives each key the legacy enumerator it replaced (`STRING_FOR_ERROR_SD_CARD` for
`ErrorSdCard`). The generator does not read it: it is the data of `scripts/codemods/l10n_respell.py`, which a branch
opened before the legacy strings were deleted runs after merging next, to respell their names as these.

Rules (`scripts/layers.toml`, library `ui-l10n`, held `clean = true`):
- Only the UI includes or imports it: `src/ui`, and the legacy UI code under `src/deluge/ports` and `src/deluge/hid`
  (`scripts/layers.toml`'s `below-ui-no-l10n`, `scripts/check_layer_rules.py`'s `below-ui-no-l10n-import`). A layer
  below reports an outcome or a code, or names a domain value, and the UI picks the words.
- Includes only `board_config.h`, for the tables' SDRAM placement; imports only the standard library.
- No mutable global but the selected locale, a function-local `constinit` static behind `current()`.
- Never names the domain: a name map (a param's, an effect's) lives in the UI and returns a `TextId`.
