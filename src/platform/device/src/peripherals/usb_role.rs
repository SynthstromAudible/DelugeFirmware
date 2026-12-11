//! What the USB port is for (`libdeluge/usb.h`'s `DelugeUsbRole`), and the session each role runs: pure logic, so
//! the host model and the board share it and the host tests reach it.

/// The role the app asks for.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Role {
    /// Host first; with no device connected within the window, the computer's peripheral.
    Auto,
    /// The computer's peripheral.
    Computer,
    /// A host for MIDI devices.
    Devices,
}

/// A role's C value; one this firmware doesn't know (written by another) reads as Auto, the default.
pub fn role_from_c(raw: u8) -> Role {
    match raw {
        1 => Role::Computer,
        2 => Role::Devices,
        _ => Role::Auto,
    }
}

/// What the port runs next.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Session {
    /// A host that becomes the peripheral if nothing connects within the window.
    Window,
    /// A host.
    Host,
    /// The computer's peripheral.
    Device,
}

/// The session a role starts.
pub fn session_for(role: Role) -> Session {
    match role {
        Role::Auto => Session::Window,
        Role::Computer => Session::Device,
        Role::Devices => Session::Host,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn each_role_reads_from_its_value_and_an_unknown_one_reads_as_auto() {
        assert_eq!(role_from_c(0), Role::Auto);
        assert_eq!(role_from_c(1), Role::Computer);
        assert_eq!(role_from_c(2), Role::Devices);
        assert_eq!(role_from_c(3), Role::Auto);
        assert_eq!(role_from_c(255), Role::Auto);
    }

    #[test]
    fn each_role_starts_its_session() {
        assert_eq!(session_for(Role::Auto), Session::Window);
        assert_eq!(session_for(Role::Computer), Session::Device);
        assert_eq!(session_for(Role::Devices), Session::Host);
    }
}
