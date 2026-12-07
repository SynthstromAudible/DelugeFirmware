//! Reading git's answers into an identity: shared by the build script, which asks git, and the tests.
use std::string::String;

/// The commit and dirty flag git's answers make: `head` is `git rev-parse --short HEAD`'s output, `status` is
/// `git status --porcelain`'s, each `None` when git failed. Outside a work tree the commit is "unknown" and the tree
/// clean, so a build from an exported tarball still builds.
pub fn identity_from(head: Option<&str>, status: Option<&str>) -> (String, bool) {
    match head.map(str::trim).filter(|head| !head.is_empty()) {
        Some(head) => (
            String::from(head),
            status.is_some_and(|status| !status.trim().is_empty()),
        ),
        None => (String::from("unknown"), false),
    }
}

/// The identity `scripts/tasks/build_identity.py` wrote for this build: the commit on the first line, `1` or `0` for
/// the dirty flag on the second. `None` when the text is not that.
pub fn identity_from_file(text: &str) -> Option<(String, bool)> {
    let mut lines = text.lines();
    let commit = lines
        .next()
        .map(str::trim)
        .filter(|commit| !commit.is_empty())?;
    let dirty = match lines.next().map(str::trim)? {
        "1" => true,
        "0" => false,
        _ => return None,
    };
    Some((String::from(commit), dirty))
}
