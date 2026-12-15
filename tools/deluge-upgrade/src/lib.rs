//! The Deluge file upgrader: reads a song or preset as the firmware reads it, converts every form the latest
//! releases no longer write and every form this firmware reads only as its own (a DX7 on an oscillator becomes the
//! sound's DX7 engine), and writes the firmware's JSON.
#![forbid(unsafe_code)]

pub mod passes;
pub mod report;
pub mod scale_ids;
pub mod settings;
pub mod tree;
pub mod upgrade;
pub mod version;

/// Why a file could not be upgraded.
#[derive(Debug, thiserror::Error)]
pub enum UpgradeError {
    /// The file is not a document the firmware would read.
    #[error("not a Deluge document: {0}")]
    Malformed(&'static str),
    /// The file's tags do not nest: an end tag closes another element than the one open, or an element is never
    /// closed. The firmware's parser refuses such a file; the message names the tags and lines so it can be fixed.
    #[error("bad tags: {0}")]
    BadTags(String),
    /// The file could not be read or written.
    #[error(transparent)]
    Io(#[from] std::io::Error),
}

/// Every song or preset XML under `input` (or `input` itself), with its path relative to where it was found. A card's
/// settings are not songs: `SETTINGS/` is not walked and the card root's `MIDIDevices.XML` is left out (the settings
/// pass converts them, [`settings::convert_settings`]).
pub fn documents(
    input: &std::path::Path,
) -> std::io::Result<Vec<(std::path::PathBuf, std::path::PathBuf)>> {
    if input.is_file() {
        let name = input
            .file_name()
            .map(std::path::PathBuf::from)
            .unwrap_or_default();
        return Ok(vec![(input.to_path_buf(), name)]);
    }
    let mut found = Vec::new();
    if input
        .file_name()
        .and_then(|n| n.to_str())
        .is_some_and(|n| n.eq_ignore_ascii_case(settings::SETTINGS_DIR))
    {
        return Ok(found);
    }
    let mut pending = vec![input.to_path_buf()];
    while let Some(dir) = pending.pop() {
        for entry in std::fs::read_dir(&dir)? {
            let path = entry?.path();
            let named = |name: &str| {
                path.file_name()
                    .and_then(|n| n.to_str())
                    .is_some_and(|n| n.eq_ignore_ascii_case(name))
            };
            if path.is_dir() {
                if !named(settings::SETTINGS_DIR) {
                    pending.push(path);
                }
            } else if path
                .extension()
                .is_some_and(|e| e.eq_ignore_ascii_case("xml"))
                && !(dir == input && named(settings::ROOT_DEVICES_XML))
            {
                let relative = path.strip_prefix(input).unwrap_or(&path).to_path_buf();
                found.push((path, relative));
            }
        }
    }
    found.sort();
    Ok(found)
}
