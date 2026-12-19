//! The parts of a 32-bit little-endian ELF the decoder reads: sections by name, the build id, bytes by address.

const SHT_NOTE: u32 = 7;
const SHT_NOBITS: u32 = 8;
const SHF_ALLOC: u32 = 2;

/// One section header.
#[derive(Clone, Debug)]
pub struct Section {
    pub name: String,
    pub kind: u32,
    pub flags: u32,
    pub addr: u32,
    pub offset: u32,
    pub size: u32,
}

/// An ELF file's bytes and section headers.
pub struct Elf {
    data: Vec<u8>,
    pub sections: Vec<Section>,
}

fn u16_at(d: &[u8], o: usize) -> Option<u16> {
    Some(u16::from_le_bytes(d.get(o..o + 2)?.try_into().ok()?))
}
fn u32_at(d: &[u8], o: usize) -> Option<u32> {
    Some(u32::from_le_bytes(d.get(o..o + 4)?.try_into().ok()?))
}

impl Elf {
    pub fn parse(data: Vec<u8>) -> Result<Self, String> {
        if data.get(..4) != Some(b"\x7fELF") {
            return Err("not an ELF file".into());
        }
        if data.get(4..6) != Some(&[1, 1]) {
            return Err("not a 32-bit little-endian ELF".into());
        }
        let bad = || "truncated section headers".to_string();
        let shoff = u32_at(&data, 0x20).ok_or_else(bad)? as usize;
        let entsize = usize::from(u16_at(&data, 0x2e).ok_or_else(bad)?);
        let count = usize::from(u16_at(&data, 0x30).ok_or_else(bad)?);
        let strndx = usize::from(u16_at(&data, 0x32).ok_or_else(bad)?);
        let field = |i: usize, o: usize| u32_at(&data, shoff + i * entsize + o).ok_or_else(bad);
        let names = field(strndx, 0x10)? as usize;
        let mut sections = Vec::with_capacity(count);
        for i in 0..count {
            let at = names + field(i, 0)? as usize;
            let end = data
                .get(at..)
                .and_then(|s| s.iter().position(|&c| c == 0))
                .ok_or_else(bad)?;
            sections.push(Section {
                name: String::from_utf8_lossy(&data[at..at + end]).into_owned(),
                kind: field(i, 4)?,
                flags: field(i, 8)?,
                addr: field(i, 0xc)?,
                offset: field(i, 0x10)?,
                size: field(i, 0x14)?,
            });
        }
        Ok(Self { data, sections })
    }

    fn bytes(&self, s: &Section) -> Option<&[u8]> {
        if s.kind == SHT_NOBITS {
            return None;
        }
        // In usize: a malformed header's offset and size can overflow u32.
        self.data
            .get(s.offset as usize..s.offset as usize + s.size as usize)
    }

    /// The contents of the section named @p name.
    pub fn section(&self, name: &str) -> Option<&[u8]> {
        self.sections
            .iter()
            .find(|s| s.name == name)
            .and_then(|s| self.bytes(s))
    }

    /// The GNU build id, from the first note section that carries one.
    pub fn build_id(&self) -> Option<Vec<u8>> {
        self.sections
            .iter()
            .filter(|s| s.kind == SHT_NOTE)
            .find_map(|s| {
                let note = self.bytes(s)?;
                let (name_size, id_size, kind) =
                    (u32_at(note, 0)?, u32_at(note, 4)?, u32_at(note, 8)?);
                let id_at = 12 + ((name_size as usize + 3) & !3);
                (kind == 3 && note.get(12..15) == Some(b"GNU"))
                    .then(|| {
                        note.get(id_at..id_at + id_size as usize)
                            .map(<[u8]>::to_vec)
                    })
                    .flatten()
            })
    }

    /// @p len bytes at address @p addr in a loaded section.
    pub fn read(&self, addr: u32, len: usize) -> Option<&[u8]> {
        let s = self.sections.iter().find(|s| {
            s.flags & SHF_ALLOC != 0
                && s.addr <= addr
                && u64::from(addr) + len as u64 <= u64::from(s.addr) + u64::from(s.size)
        })?;
        let at = (addr - s.addr) as usize;
        self.bytes(s)?.get(at..at + len)
    }
}

/// A minimal ELF32 for tests: the given sections, then a section-name table.
#[cfg(any(test, feature = "testing"))]
pub fn build_elf(sections: &[(&str, u32, u32, u32, &[u8])]) -> Vec<u8> {
    let mut names = vec![0u8];
    let mut name_at = Vec::new();
    for (name, ..) in sections {
        name_at.push(names.len() as u32);
        names.extend_from_slice(name.as_bytes());
        names.push(0);
    }
    let strtab_name = names.len() as u32;
    names.extend_from_slice(b".shstrtab\0");
    let mut data = vec![0u8; 52];
    let mut placed = Vec::new();
    for (_, _, _, _, bytes) in sections {
        placed.push(data.len() as u32);
        data.extend_from_slice(bytes);
    }
    let names_at = data.len() as u32;
    data.extend_from_slice(&names);
    while data.len() % 4 != 0 {
        data.push(0);
    }
    let shoff = data.len() as u32;
    let mut header = |name: u32, kind: u32, flags: u32, addr: u32, offset: u32, size: u32| {
        for v in [name, kind, flags, addr, offset, size, 0, 0, 4, 0] {
            data.extend_from_slice(&v.to_le_bytes());
        }
    };
    header(0, 0, 0, 0, 0, 0);
    for (i, (_, kind, flags, addr, bytes)) in sections.iter().enumerate() {
        header(
            name_at[i],
            *kind,
            *flags,
            *addr,
            placed[i],
            bytes.len() as u32,
        );
    }
    header(strtab_name, 3, 0, 0, names_at, names.len() as u32);
    data[..4].copy_from_slice(b"\x7fELF");
    data[4] = 1;
    data[5] = 1;
    data[6] = 1;
    data[0x20..0x24].copy_from_slice(&shoff.to_le_bytes());
    data[0x2e..0x30].copy_from_slice(&40u16.to_le_bytes());
    data[0x30..0x32].copy_from_slice(&((sections.len() + 2) as u16).to_le_bytes());
    data[0x32..0x34].copy_from_slice(&((sections.len() + 1) as u16).to_le_bytes());
    data
}

/// A GNU build-id note holding @p id.
#[cfg(any(test, feature = "testing"))]
pub fn build_id_note(id: &[u8]) -> Vec<u8> {
    let mut note = Vec::new();
    for v in [4u32, id.len() as u32, 3] {
        note.extend_from_slice(&v.to_le_bytes());
    }
    note.extend_from_slice(b"GNU\0");
    note.extend_from_slice(id);
    note
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sections_build_ids_and_loaded_bytes_read_back() {
        let note = build_id_note(&[1, 2, 3, 4]);
        let elf = Elf::parse(build_elf(&[
            (".rodata", 1, SHF_ALLOC, 0x2000_0000, b"src/a.rs"),
            (
                ".note.gnu.build-id",
                SHT_NOTE,
                SHF_ALLOC,
                0x2000_0010,
                &note,
            ),
            (".deluge.sites", 1, 0, 0, &[9; 16]),
        ]))
        .unwrap();
        assert_eq!(elf.section(".deluge.sites"), Some(&[9u8; 16][..]));
        assert_eq!(elf.build_id(), Some(vec![1, 2, 3, 4]));
        assert_eq!(elf.read(0x2000_0004, 4), Some(&b"a.rs"[..]));
        assert_eq!(elf.read(0x2000_0006, 4), None);
    }

    #[test]
    fn other_files_are_refused() {
        assert!(Elf::parse(b"hello".to_vec()).is_err());
    }
}
