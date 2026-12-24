# deluge_storage_files

What the browser, the loaders and the savers share about the card's files. The north star's `storage/files/`
(browse, load and save, the settings store) grows here as `src/deluge/storage/` is rewritten.

- `deluge.storage.files.name_order`: the browser's order of names. Digit runs compare as numbers, case is ignored,
  '.' and '_' sort first, and, when the folder asks, note names compare as pitches.

Rules:
- Imports base/text and the standard library only (`scripts/layers.toml`, row `storage-files`).
- Namespace `deluge::storage::files`, spelled out at each use.
