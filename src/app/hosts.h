#pragma once

/// @file
/// @brief Which host has the shell: the root view changing, the guest opening over it and closing, the current host's
///        tick and frame, and every UI taken down for a song load or clear.
///
/// The two hosts are the root view (`app/root_view.h`) and the guest (`app/guest.h`); `UiHost::current_host` says
/// which one is current. Every change here tells the engine the decisions it reads of the UI's state
/// (`send_engine_decisions`) and, where the root changes, what PLAY plays (`send_play_target`).

#include "ports/view.h"

namespace deluge::app {

/// @brief Make the root scene of @p kind the root view: it opens on the current clip as the shell's root and takes
///        the focus, and the guest goes.
/// @return False for a kind with no root scene.
bool change_root(deluge::ports::view::RootKind kind);

/// @brief Make the root scene of @p kind the shell's root with no view opening, and close the guest.
void seat_root(deluge::ports::view::RootKind kind);

/// @brief Make the root scene of @p kind the shell's root beneath what is open over it, with no view opening.
void seat_root_beneath(deluge::ports::view::RootKind kind);

/// @brief Open the guest over the root view. The guest counts as open while it opens, as what its opening wakes
///        reads it current.
/// @return Whether it opened; on a refusal whatever was current before takes the focus again.
bool open_guest();

/// @brief The guest has left the root view: the root's focus comes back. The last step of the guest's close
///        (`Guest::close`).
void guest_closed();

/// @brief The current host's tick: the guest's while it is open over the root view, else the root view's; none
///        between songs.
void tick_current_host();

/// @brief The root view's per-frame steps, while it is the current host.
void run_root_frame();

/// @brief Take every UI down, as a song load or a song clear does before the outgoing song goes: the guest ends what
///        its scenes hold (`Guest::uis_taken_down`) while its stack is still whole, then every scene goes, the root's
///        too; the root view that follows opens its own.
void take_down_uis();

} // namespace deluge::app
