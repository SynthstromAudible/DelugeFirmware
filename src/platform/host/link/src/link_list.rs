//! Robin's link lists: what `robin build <build>:<list>` made for another linker, as `<list>.link.json` in the build's
//! folder of outputs.

use std::fs;
use std::hash::{DefaultHasher, Hasher};
use std::path::{Path, PathBuf};

use crate::json::Value;

/// The version of the format this reads. New keys may appear without a new version.
const VERSION: f64 = 1.0;

/// What a link list names.
#[derive(Debug, PartialEq)]
pub struct LinkList {
    /// The objects and then the archives, dependents first, with absolute paths.
    pub files: Vec<PathBuf>,
    /// The archives that go into the link whole, which are not in `files`.
    pub whole: Vec<PathBuf>,
    /// Changes when the list or one of its files does.
    pub hash: String,
    /// The build's options and their values.
    options: Vec<(String, String)>,
}

impl LinkList {
    /// Reads the list at `file`, a path in the checkout at `repo_root`, and registers it with `rerun-if-changed`.
    ///
    /// # Panics
    ///
    /// If it is missing, of another version or not this checkout's, or names a file that is not there.
    pub fn read(repo_root: &Path, file: &Path) -> LinkList {
        println!("cargo:rerun-if-changed={}", file.display());
        let text = fs::read_to_string(file)
            .unwrap_or_else(|e| panic!("{}: {e}; build it with Robin first", file.display()));
        // A list of another checkout names its files relative to that one, and this one may have some of the same names.
        let real = |path: &Path| path.canonicalize().expect("both are there");
        assert!(
            real(file).starts_with(real(repo_root)),
            "{} is not in {}: it is another checkout's build",
            file.display(),
            repo_root.display()
        );
        Self::parse(repo_root, &text).unwrap_or_else(|e| panic!("{}: {e}", file.display()))
    }

    /// The value that the build has for `option`. None if it has no such option.
    pub fn option(&self, option: &str) -> Option<&str> {
        let found = self.options.iter().find(|(name, _)| name == option);
        found.map(|(_, value)| value.as_str())
    }

    fn parse(repo_root: &Path, text: &str) -> Result<LinkList, String> {
        let list = Value::parse(text)?;
        if list.get("version").and_then(Value::number) != Some(VERSION) {
            return Err(format!("its version is not {VERSION}"));
        }
        let (mut files, mut whole) = (Vec::new(), Vec::new());
        for key in ["objects", "archives"] {
            let entries = list.get(key).and_then(Value::array);
            for entry in entries.ok_or_else(|| format!("it has no list `{key}`"))? {
                let path = entry.get("path").and_then(Value::text);
                let path = repo_root.join(path.ok_or("an entry has no path")?);
                if !path.is_file() {
                    return Err(format!(
                        "{} is missing; build with Robin again",
                        path.display()
                    ));
                }
                if entry.get("whole") == Some(&Value::Bool(true)) {
                    whole.push(path);
                } else {
                    files.push(path);
                }
            }
        }
        if files.is_empty() {
            return Err("it names nothing to link".into());
        }
        // Lists of values are of no use to a link.
        let options = match list.get("options") {
            Some(Value::Object(entries)) => entries
                .iter()
                .filter_map(|(name, value)| Some((name.clone(), value.text()?.to_owned())))
                .collect(),
            _ => Vec::new(),
        };
        let mut hasher = DefaultHasher::new();
        hasher.write(text.as_bytes());
        Ok(LinkList {
            files,
            whole,
            hash: format!("{:016x}", hasher.finish()),
            options,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn read(text: &str) -> Result<LinkList, String> {
        LinkList::parse(Path::new(env!("CARGO_MANIFEST_DIR")), text)
    }

    fn parse(text: &str) -> Result<Vec<PathBuf>, String> {
        read(text).map(|list| list.files)
    }

    #[test]
    fn takes_objects_and_archives_in_order_and_ignores_new_keys() {
        let text = r#"{"version": 1, "new": {"key": [1, null]}, "archives": [{"path": "src/link.rs", "whole": false},
            {"path": "src/json.rs", "hash": "x"}], "objects": [{"path": "Cargo.toml"}]}"#;
        let root = Path::new(env!("CARGO_MANIFEST_DIR"));
        let expected = ["Cargo.toml", "src/link.rs", "src/json.rs"].map(|path| root.join(path));
        assert_eq!(parse(text), Ok(expected.to_vec()));
    }

    #[test]
    fn tells_whole_archives_and_options() {
        let text = r#"{"version": 1, "objects": [], "archives": [{"path": "src/link.rs", "whole": true},
            {"path": "src/json.rs"}], "options": {"bench": "on", "dirs": ["a", "b"]}}"#;
        let list = read(text).unwrap();
        let root = Path::new(env!("CARGO_MANIFEST_DIR"));
        assert_eq!(list.whole, [root.join("src/link.rs")]);
        assert_eq!(list.files, [root.join("src/json.rs")]);
        assert_eq!(list.option("bench"), Some("on"));
        assert_eq!((list.option("dirs"), list.option("no")), (None, None));
    }

    #[test]
    fn refuses_what_it_cannot_link() {
        let list = |version: u32, entry: &str| {
            format!(r#"{{"version": {version}, "objects": [], "archives": [{entry}]}}"#)
        };
        assert!(parse(&list(2, "")).unwrap_err().contains("version"));
        assert!(parse(&list(1, "")).unwrap_err().contains("nothing to link"));
        assert!(
            parse(&list(1, r#"{"path": "no.a"}"#))
                .unwrap_err()
                .contains("missing")
        );
        assert!(parse(r#"{"version": 1}"#).unwrap_err().contains("objects"));
    }
}
