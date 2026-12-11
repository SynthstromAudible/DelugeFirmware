//! The process-wide in-RAM disk image that
//! [`FileBlockDevice`](crate::block_dev::FileBlockDevice) serves.
//!
//! Only one image is live at a time; tests that use it must serialize.
//!
//! The image is held sparse, in pages, and only the pages that hold a non-zero byte take memory.
//! The FAT32 fixture is a 2.5 GiB card with about 70 MiB written, so a dense copy would cost the
//! whole 2.5 GiB per load. Each image file is read once per process; later loads of the same path
//! share its pages and copy a page only when a test writes to it.
use std::collections::HashMap;
use std::io::Read;
use std::sync::{Arc, Mutex};

/// Bytes per page.
const PAGE: usize = 64 * 1024;

/// A page of zeros. Comparing a slice with it is a `memcmp` even in an unoptimised build, where a
/// byte loop over a 2.5 GiB image takes seconds.
static ZERO_PAGE: [u8; PAGE] = [0; PAGE];

/// A page of the image, shared with the image file's cached pages until a write copies it.
type Page = Arc<Vec<u8>>;

/// A sparse disk image: a page absent from `pages` reads as zeros.
#[derive(Clone, Default)]
struct Image {
    len: u64,
    pages: HashMap<u64, Page>,
}

impl Image {
    /// The image of `reader`'s bytes, keeping only the pages with a non-zero byte.
    fn read_from(mut reader: impl Read) -> std::io::Result<Self> {
        let mut image = Image::default();
        let mut buf = vec![0u8; PAGE];
        loop {
            let mut filled = 0;
            while filled < PAGE {
                match reader.read(&mut buf[filled..])? {
                    0 => break,
                    n => filled += n,
                }
            }
            if filled == 0 {
                return Ok(image);
            }
            if buf[..filled] != ZERO_PAGE[..filled] {
                let mut page = vec![0u8; PAGE];
                page[..filled].copy_from_slice(&buf[..filled]);
                image.pages.insert(image.len / PAGE as u64, Arc::new(page));
            }
            image.len += filled as u64;
            if filled < PAGE {
                return Ok(image);
            }
        }
    }
}

static DISK: Mutex<Option<Image>> = Mutex::new(None);

/// Each image file's pages, read once per process.
static FILES: Mutex<Option<HashMap<String, Image>>> = Mutex::new(None);

/// Handle to the shared disk image.
pub struct RamDisk;

impl RamDisk {
    /// Loads a card image file, replacing the current image.
    ///
    /// Writes mutate the loaded image, never the file's cached pages, so each load starts from
    /// the file's content.
    pub fn load(image_path: &str) -> Self {
        let mut files = FILES.lock().unwrap();
        let files = files.get_or_insert_with(HashMap::new);
        let image = files
            .entry(image_path.to_owned())
            .or_insert_with(|| {
                let file = std::fs::File::open(image_path).expect("open image");
                Image::read_from(std::io::BufReader::with_capacity(PAGE, file)).expect("read image")
            })
            .clone();
        *DISK.lock().unwrap() = Some(image);
        RamDisk
    }

    /// Reads from byte offset `pos` into `buf`; returns the bytes copied (`0` at or past the end).
    pub fn read_at(pos: u64, buf: &mut [u8]) -> usize {
        let d = DISK.lock().unwrap();
        let Some(image) = d.as_ref() else { return 0 };
        if pos >= image.len {
            return 0;
        }
        let n = (buf.len() as u64).min(image.len - pos) as usize;
        let mut done = 0;
        while done < n {
            let at = pos + done as u64;
            let (index, offset) = (at / PAGE as u64, (at % PAGE as u64) as usize);
            let take = (PAGE - offset).min(n - done);
            let out = &mut buf[done..done + take];
            match image.pages.get(&index) {
                Some(page) => out.copy_from_slice(&page[offset..offset + take]),
                None => out.fill(0),
            }
            done += take;
        }
        n
    }

    /// Writes `buf` at byte offset `pos`, zero-extending the image if the write runs past its end.
    pub fn write_at(pos: u64, buf: &[u8]) {
        let mut d = DISK.lock().unwrap();
        let image = d.get_or_insert_with(Image::default);
        image.len = image.len.max(pos + buf.len() as u64);
        let mut done = 0;
        while done < buf.len() {
            let at = pos + done as u64;
            let (index, offset) = (at / PAGE as u64, (at % PAGE as u64) as usize);
            let take = (PAGE - offset).min(buf.len() - done);
            let page = image
                .pages
                .entry(index)
                .or_insert_with(|| Arc::new(vec![0u8; PAGE]));
            Arc::make_mut(page)[offset..offset + take].copy_from_slice(&buf[done..done + take]);
            done += take;
        }
    }

    /// Returns the image size in bytes.
    pub fn len() -> u64 {
        DISK.lock().unwrap().as_ref().map_or(0, |image| image.len)
    }
}
