// tests/support/mocks/mock_file_io.h
#pragma once

#include "libdeluge/types.h"
#include <cstdint>
extern "C" {
#include "libdeluge/file_io.h"
}

/// Test-only: clears all mock state. Call at the start of every spec that
/// touches the mock, so cases don't see each other's files/directories.
void mock_file_io_reset();

/// @brief Test-only: force @p path to fail with @p status on open/dir_open/mkdir/rename, even when
///        the path EXISTS in the mock.
///
/// Models a `DELUGE_ERR_BUSY` rejection, where the filesystem refuses to answer rather than
/// reporting absence.
/// @param path   The path to fail; for rename, matches `old_path`.
/// @param status The status to return in place of the normal result.
void mock_file_io_inject_status(const char* path, DelugeStatus status);

/// @brief Test-only: force a rename of @p old_path to fail with @p status, leaving its opens alone (a write that
///        succeeds and then cannot be renamed into place).
void mock_file_io_inject_rename_status(const char* old_path, DelugeStatus status);

/// @brief Test-only: make writes to @p path fail with @p status once they would take the file past @p after_bytes
///        (a card filling up partway through a file).
void mock_file_io_inject_write_status(const char* path, uint32_t after_bytes, DelugeStatus status);

/// @brief Test-only: drop all injections set via mock_file_io_inject_status().
///
/// Also done by mock_file_io_reset(). Clears the rename-only injections too.
void mock_file_io_clear_injections();
