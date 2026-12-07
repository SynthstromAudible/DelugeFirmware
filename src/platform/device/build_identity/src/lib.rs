//! The commit and work-tree state this image was built from: `deluge_build_identity()`.
#![no_std]

#[cfg(test)]
extern crate std;

use core::ffi::c_char;

#[cfg(test)]
#[path = "identity.rs"]
mod identity;
#[cfg(test)]
use identity::{identity_from, identity_from_file};

/// `DelugeBuildIdentity` (include/libdeluge/build_identity.h): `sys` re-exports this type under the header's name.
#[repr(C)]
pub struct DelugeBuildIdentity {
    /// git's short commit hash, NUL-terminated; "unknown" outside a work tree, "test" in a test build.
    pub commit: *const c_char,
    /// The work tree had uncommitted changes when the image was built.
    pub dirty: bool,
}

// SAFETY: the one value is immutable static data, its pointer into a `'static` string.
unsafe impl Sync for DelugeBuildIdentity {}

const COMMIT: &str = concat!(env!("DELUGE_BUILD_COMMIT"), "\0");

static IDENTITY: DelugeBuildIdentity = DelugeBuildIdentity {
    commit: COMMIT.as_ptr().cast(),
    dirty: matches!(env!("DELUGE_BUILD_DIRTY").as_bytes(), b"1"),
};

/// The commit and work-tree state this image was built from; never null, never changes.
#[no_mangle]
pub extern "C" fn deluge_build_identity() -> *const DelugeBuildIdentity {
    &IDENTITY
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::ffi::CStr;
    use std::string::String;

    #[test]
    fn without_git_the_identity_is_test_and_clean() {
        let id = unsafe { &*deluge_build_identity() };
        assert_eq!(
            unsafe { CStr::from_ptr(id.commit) }.to_str().unwrap(),
            "test"
        );
        assert!(!id.dirty);
    }

    #[test]
    fn outside_a_work_tree_it_is_unknown_and_clean() {
        assert_eq!(identity_from(None, None), (String::from("unknown"), false));
    }

    #[test]
    fn a_non_empty_status_is_dirty() {
        assert_eq!(
            identity_from(Some("abc1234"), Some(" M a.cpp")),
            (String::from("abc1234"), true)
        );
    }

    #[test]
    fn an_empty_status_is_clean() {
        assert_eq!(
            identity_from(Some("abc1234"), Some("")),
            (String::from("abc1234"), false)
        );
    }

    #[test]
    fn an_identity_file_gives_its_commit_and_dirty_flag() {
        assert_eq!(
            identity_from_file("abc1234\n1\n"),
            Some((String::from("abc1234"), true))
        );
        assert_eq!(
            identity_from_file("abc1234\n0\n"),
            Some((String::from("abc1234"), false))
        );
    }

    #[test]
    fn a_malformed_identity_file_is_refused() {
        assert_eq!(identity_from_file(""), None);
        assert_eq!(identity_from_file("abc1234\n"), None);
        assert_eq!(identity_from_file("abc1234\nyes\n"), None);
    }
}
