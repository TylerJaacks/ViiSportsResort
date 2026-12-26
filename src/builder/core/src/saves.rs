//! Backs up, restores and moves the game's saves between this PC and a headset. A save names its players by their
//! Miis' create IDs, so the Mii database always goes with it.
use crate::config::write_atomic;
use crate::mii_db::{self, MiiDatabase};
use crate::quest::Headset;
use crate::{launcher, process, Workspace};
use anyhow::{bail, ensure, Context, Result};
use chrono::{Local, NaiveDateTime, TimeZone};
use serde::Serialize;
use std::fs;
use std::io::{Read, Write};
use std::path::Path;
use std::time::UNIX_EPOCH;

/// Below the NAND. 525a5450 is the PAL game, RZTP.
pub const SAVE: &str = "title/00010004/525a5450/data/Sports2.dat";
const BANNER: &str = "title/00010004/525a5450/data/banner.bin";
/// The save comes last: if writing stops halfway, the old progress is still there.
const FILES: [&str; 3] = [mii_db::NAND_PATH, BANNER, SAVE];
const LARGEST_FILE: u64 = 16 << 20;

/// The file names in a backup, which has no folders.
fn short(file: &str) -> &str {
    file.rsplit('/').next().unwrap()
}

/// The files of one save with their contents.
#[derive(Default)]
struct Set(Vec<(&'static str, Vec<u8>)>);

impl Set {
    fn get(&self, file: &str) -> Option<&[u8]> {
        self.0.iter().find(|f| f.0 == file).map(|f| f.1.as_slice())
    }

    /// Refuses what must not replace a good save.
    fn check(&self) -> Result<()> {
        check_save(self.get(SAVE).context("There is no save yet. Play the game first.")?)?;
        MiiDatabase::parse(self.get(mii_db::NAND_PATH).context("There are no Miis with this save.")?.to_vec())
            .context("The Miis of this save are damaged")?;
        Ok(())
    }
}

/// Sports2.dat: "WSP2", a version, the end of its data and a CRC-32 of that data from byte 16 on. (Found from a real
/// save; see NOTES.md.)
fn check_save(data: &[u8]) -> Result<()> {
    let word = |at: usize| u32::from_be_bytes(data[at..at + 4].try_into().unwrap());
    ensure!(data.len() > 16 && data.starts_with(b"WSP2"), "The save is not a Wii Sports Resort save.");
    let body = data.get(16..word(8) as usize).context("The save is damaged.")?;
    let mut crc = flate2::Crc::new();
    crc.update(body);
    ensure!(crc.sum() == word(12), "The save is damaged.");
    Ok(())
}

#[derive(Serialize)]
pub struct Side {
    /// When the save was last written, in seconds since 1970, or nothing without a save.
    pub saved: Option<i64>,
    pub running: bool,
}

#[derive(Clone, Serialize)]
pub struct Backup {
    pub name: String,
    pub time: i64,
    pub quest: bool,
    /// Made by the builder before it replaced this save.
    pub automatic: bool,
}

pub struct Saves<'a> {
    pub ws: &'a Workspace,
}

impl Saves<'_> {
    pub fn side(&self, quest: bool) -> Result<Side> {
        if quest {
            let headset = Headset::connect(self.ws)?;
            ensure!(headset.has_game()?, "ViiSports is not set up on this headset.");
            return Ok(Side { saved: headset.modified(SAVE)?, running: headset.game_running()? });
        }
        let saved = fs::metadata(self.ws.nand_file(SAVE)?).ok().map(|m| m.modified()).transpose()?;
        let saved = saved.and_then(|t| t.duration_since(UNIX_EPOCH).ok()).map(|t| t.as_secs() as i64);
        Ok(Side { saved, running: process::game_running() })
    }

    /// The newest first.
    pub fn backups(&self) -> Result<Vec<Backup>> {
        let folder = self.ws.save_backups();
        if !folder.exists() {
            return Ok(Vec::new());
        }
        let mut list = Vec::new();
        for entry in fs::read_dir(folder)? {
            let entry = entry?;
            let name = entry.file_name().to_string_lossy().into_owned();
            let Some(stem) = name.strip_suffix(".zip") else { continue };
            // A renamed backup is shown with the file's own date.
            let time = stem.get(..15).and_then(|t| NaiveDateTime::parse_from_str(t, "%Y%m%d_%H%M%S").ok())
                .and_then(|t| Local.from_local_datetime(&t).earliest()).map(|t| t.timestamp());
            let time = match time {
                Some(time) => time,
                None => entry.metadata()?.modified()?.duration_since(UNIX_EPOCH).map_or(0, |t| t.as_secs() as i64),
            };
            list.push(Backup { time, quest: stem.contains("_quest"), automatic: stem.ends_with("_auto"), name });
        }
        list.sort_by(|a, b| (b.time, &b.name).cmp(&(a.time, &a.name)));
        Ok(list)
    }

    pub fn back_up(&self, quest: bool) -> Result<()> {
        let set = self.place(quest)?.read()?;
        set.check()?;
        self.keep(&set, quest, false)
    }

    /// Puts a backup back on this PC or the headset.
    pub fn restore(&self, name: &str, quest: bool) -> Result<()> {
        let backup = self.backups()?.into_iter().find(|b| b.name == name).context("That backup is no longer there.")?;
        let set = unpack(&self.ws.save_backups().join(backup.name))?;
        self.replace(&set, &self.place(quest)?, quest)
    }

    /// Replaces the save and Miis on one side with those of the other.
    pub fn transfer(&self, to_quest: bool) -> Result<()> {
        let set = self.place(!to_quest)?.read()?;
        self.replace(&set, &self.place(to_quest)?, to_quest)
    }

    fn replace(&self, set: &Set, place: &Place, quest: bool) -> Result<()> {
        set.check()?;
        // Even a damaged one is kept, so this is not checked.
        let old = place.read()?;
        if !old.0.is_empty() {
            self.keep(&old, quest, true).context("The backup could not be made; nothing was changed")?;
        }
        place.write(set)
    }

    /// Finds the save of a side, whose game must be closed.
    fn place(&self, quest: bool) -> Result<Place<'_>> {
        if quest {
            let headset = Headset::connect(self.ws)?;
            headset.require_stopped_game()?;
            ensure!(headset.has_game()?, "ViiSports is not set up on this headset. Install it and copy the game data first (Build page, Quest).");
            let working = self.ws.at("build/builder/quest/saves");
            return Ok(Place::Quest(headset, working));
        }
        if process::game_running() {
            bail!("Close ViiSports on this computer first.");
        }
        ensure!(launcher::is_built(self.ws), "The game is not built on this computer yet.");
        Ok(Place::Pc(self.ws))
    }

    fn keep(&self, set: &Set, quest: bool, automatic: bool) -> Result<()> {
        let mut zip = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
        for (file, data) in &set.0 {
            zip.start_file(short(file), zip::write::SimpleFileOptions::default())?;
            zip.write_all(data)?;
        }
        let name = format!("{}_{}{}.zip", Local::now().format("%Y%m%d_%H%M%S_%3f"), if quest { "quest" } else { "pc" },
            if automatic { "_auto" } else { "" });
        write_atomic(&self.ws.save_backups().join(name), &zip.finish()?.into_inner())
    }
}

enum Place<'a> {
    Pc(&'a Workspace),
    Quest(Headset, std::path::PathBuf),
}

impl Place<'_> {
    fn read(&self) -> Result<Set> {
        let mut set = Set::default();
        if let Place::Quest(_, working) = self {
            fs::create_dir_all(working)?;
        }
        for file in FILES {
            let path = match self {
                Place::Pc(ws) => ws.nand_file(file)?,
                Place::Quest(headset, working) => {
                    let path = working.join(short(file));
                    if !headset.pull(file, &path)? {
                        continue;
                    }
                    path
                }
            };
            if path.exists() {
                set.0.push((file, fs::read(&path).with_context(|| format!("{} could not be read", path.display()))?));
            }
        }
        Ok(set)
    }

    fn write(&self, set: &Set) -> Result<()> {
        match self {
            Place::Pc(ws) => {
                ensure!(!process::game_running(), "Close ViiSports on this computer first.");
                set.0.iter().try_for_each(|(file, data)| write_atomic(&ws.nand_file(file)?, data))
            }
            Place::Quest(headset, working) => {
                fs::create_dir_all(working)?;
                let files: Vec<_> = set.0.iter().map(|(file, _)| (*file, working.join(short(file)))).collect();
                for ((_, data), (_, path)) in set.0.iter().zip(&files) {
                    fs::write(path, data)?;
                }
                headset.push(&files.iter().map(|(file, path)| (*file, path.as_path())).collect::<Vec<_>>())
            }
        }
    }
}

fn unpack(file: &Path) -> Result<Set> {
    let damaged = "This backup is damaged";
    let mut zip = zip::ZipArchive::new(fs::File::open(file)?).context(damaged)?;
    let mut set = Set::default();
    for file in FILES {
        let mut entry = match zip.by_name(short(file)) {
            Ok(entry) => entry,
            Err(zip::result::ZipError::FileNotFound) => continue,
            Err(error) => return Err(error).context(damaged),
        };
        ensure!(entry.size() <= LARGEST_FILE, damaged);
        let mut data = Vec::new();
        entry.by_ref().take(LARGEST_FILE).read_to_end(&mut data).context(damaged)?;
        set.0.push((file, data));
    }
    Ok(set)
}
