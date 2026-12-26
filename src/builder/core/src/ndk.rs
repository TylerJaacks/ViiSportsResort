//! Gets the headers and system libraries for Android arm64 out of the NDK archive on Google's server: about 10 MB of
//! its 834 MB. The compiler and linker are the ones that the desktop build uses too.
use crate::process::{Cancel, Log};
use crate::{tools, Workspace};
use anyhow::{ensure, Context, Result};
use sha2::{Digest, Sha256};
use std::fs;
use std::io::{self, Read, Seek, SeekFrom};
use zip::ZipArchive;

pub const VERSION: &str = "29.0.14206865";
const URL: &str = "https://dl.google.com/android/repository/android-ndk-r29-windows.zip";
const LENGTH: u64 = 833_850_862;
/// The parts of the archive to get, as start and length: the wanted files, then the archive's list of files.
const RANGES: [(u64, u64); 7] = [(582_222_827, 61_529), (616_564_261, 426), (618_315_062, 24_282), (736_147_820, 6_049_750),
    (743_615_286, 2_378_872), (758_395_181, 280_035), (832_500_343, LENGTH - 832_500_343)];
const INSIDE: &str = "android-ndk-r29/toolchains/llvm/prebuilt/windows-x86_64/";
/// Of the names and contents of all files that are kept.
const SHA256: &str = "3275d9f03ce893fa7d4df8519a4dc30729cea5068c0c87e29a3b0f2bfcbbd332";
/// About what is downloaded.
pub const SIZE: u64 = 10_100_000;

pub const FOLDER: &str = "tools/portable-tools/ndk-r29";
/// Written last.
pub const PROOF: &str = "tools/portable-tools/ndk-r29/viisports-ndk.txt";
pub const LIBRARIES: &str = "sysroot/usr/lib/aarch64-linux-android/29";
pub const RUNTIME: &str = "lib/clang/21/lib/linux";

fn wanted(name: &str) -> bool {
    if name.ends_with('/') {
        return false; // a folder
    }
    if let Some(header) = name.strip_prefix("sysroot/usr/include/") {
        return !["arm-linux-androideabi/", "i686-linux-android/", "riscv64-linux-android/", "x86_64-linux-android/"]
            .iter().any(|other| header.starts_with(other));
    }
    if let Some(library) = name.strip_prefix(LIBRARIES).and_then(|n| n.strip_prefix('/')) {
        return library.ends_with(".so") || library == "crtbegin_so.o" || library == "crtend_so.o";
    }
    name == "sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
        || name.strip_prefix(RUNTIME).is_some_and(|n| ["/libclang_rt.builtins-aarch64-android.a", "/aarch64/libunwind.a", "/aarch64/libatomic.a"].contains(&n))
}

/// A file of which only some parts are here.
struct Parts {
    at: u64,
    length: u64,
    parts: Vec<(u64, Vec<u8>)>,
}
impl Read for Parts {
    fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        if self.at >= self.length {
            return Ok(0);
        }
        let (from, data) = self.parts.iter().find(|(from, data)| (*from..from + data.len() as u64).contains(&self.at))
            .ok_or_else(|| io::Error::other("The NDK archive is not laid out as expected"))?;
        let read = (&data[(self.at - from) as usize..]).read(buffer)?;
        self.at += read as u64;
        Ok(read)
    }
}
impl Seek for Parts {
    fn seek(&mut self, to: SeekFrom) -> io::Result<u64> {
        self.at = match to {
            SeekFrom::Start(at) => at,
            SeekFrom::End(by) => self.length.saturating_add_signed(by),
            SeekFrom::Current(by) => self.at.saturating_add_signed(by),
        };
        Ok(self.at)
    }
}

pub fn installed(ws: &Workspace) -> bool {
    ws.at(PROOF).is_file()
}

pub fn install(ws: &Workspace, log: Log, cancel: &Cancel) -> Result<()> {
    if installed(ws) {
        return Ok(());
    }
    log(&format!("Downloading the Android headers and libraries (NDK {VERSION}, {} MB of it) from dl.google.com...", SIZE / 1_000_000));
    let mut parts = Vec::new();
    for (from, length) in RANGES {
        parts.push((from, tools::download_range(URL, from, length, log, cancel)?));
    }
    log("Unpacking them...");
    let mut archive = ZipArchive::new(Parts { at: 0, length: LENGTH, parts }).context("The NDK archive could not be read")?;
    let mut names: Vec<String> = archive.file_names().filter(|n| n.strip_prefix(INSIDE).is_some_and(wanted)).map(str::to_owned).collect();
    names.sort();
    let folder = ws.at(FOLDER);
    // Nothing else is ever put there.
    if folder.exists() {
        fs::remove_dir_all(&folder)?;
    }
    let mut all = Sha256::new();
    for name in &names {
        cancel.check()?;
        let mut data = Vec::new();
        archive.by_name(name)?.read_to_end(&mut data)?;
        let name = &name[INSIDE.len()..];
        all.update(format!("{name} {:x}\n", Sha256::digest(&data)));
        let target = folder.join(name);
        fs::create_dir_all(target.parent().unwrap())?;
        fs::write(target, data)?;
    }
    let hash = format!("{:x}", all.finalize());
    ensure!(hash == SHA256, "The download of the Android headers and libraries is not the expected one (SHA-256 {hash}).");
    Ok(fs::write(ws.at(PROOF), format!("Parts of the Android NDK {VERSION}, from {URL}\n"))?)
}
