//! What the Miis page does with the database, on this PC or on a headset.
use crate::mii::{self, CreateId, Data, MiiFields};
use crate::mii_db::{crc16, MiiDatabase};
use crate::{process, quest, Workspace};
use anyhow::{bail, ensure, Context, Result};
use serde::Serialize;
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Serialize)]
pub struct MiiEntry {
    /// The create ID in hex. It stays the same when the list changes; the slot may not.
    pub id: String,
    pub slot: usize,
    pub fields: MiiFields,
}

#[derive(Serialize)]
pub struct MiiList {
    pub exists: bool,
    pub miis: Vec<MiiEntry>,
}

pub struct Miis<'a> {
    pub ws: &'a Workspace,
    pub quest: bool,
}

fn hex(id: &CreateId) -> String {
    id.iter().map(|b| format!("{b:02x}")).collect()
}

fn find(database: &MiiDatabase, id: &str) -> Result<usize> {
    database.used_slots().into_iter().find(|&i| hex(&mii::create_id(database.slot(i))) == id)
        .context("That Mii is no longer in the database.")
}

impl Miis<'_> {
    fn path(&self) -> Result<PathBuf> {
        Ok(if self.quest { quest::local_copy(self.ws) } else { self.ws.mii_database()? })
    }

    pub fn list(&self) -> Result<MiiList> {
        if self.quest {
            quest::pull(self.ws)?;
        }
        self.read()
    }

    fn read(&self) -> Result<MiiList> {
        let database = MiiDatabase::load_or_empty(&self.path()?)?;
        let entry = |slot| MiiEntry { id: hex(&mii::create_id(database.slot(slot))), slot, fields: mii::decode(database.slot(slot)) };
        Ok(MiiList { exists: self.path()?.exists(), miis: database.used_slots().into_iter().map(entry).collect() })
    }

    /// Loads the file afresh, applies a change, keeps a backup and writes it (and sends it to the headset).
    fn change(&self, change: impl FnOnce(&mut MiiDatabase) -> Result<()>) -> Result<MiiList> {
        if self.quest {
            quest::pull(self.ws)?;
        } else if process::game_running() {
            bail!("Close ViiSports first: it could overwrite the change.");
        }
        let mut database = MiiDatabase::load_or_empty(&self.path()?)?;
        change(&mut database)?;
        database.save(&self.path()?, Some(&self.ws.mii_backups()))?;
        if self.quest {
            quest::push(self.ws)?;
        }
        self.read()
    }

    /// Changes the Mii with this ID, or adds a new one.
    pub fn save(&self, id: Option<&str>, fields: &MiiFields) -> Result<MiiList> {
        self.change(|database| {
            match id {
                Some(id) => { let slot = find(database, id)?; database.update(slot, fields) }
                None => { database.add(fields)?; }
            }
            Ok(())
        })
    }

    pub fn delete(&self, id: &str) -> Result<MiiList> {
        self.change(|database| {
            let slot = find(database, id)?;
            database.remove(slot);
            Ok(())
        })
    }

    /// Adds a plain Mii without the editor: a starter face with this name, gender and favourite colour.
    pub fn quick(&self, name: &str, female: bool, color: i64) -> Result<MiiList> {
        let name = name.trim();
        ensure!(!name.is_empty(), "Give your Mii a name.");
        self.change(|database| database.add(&mii::plain(name, female, color)).map(|_| ()))
    }

    pub fn import(&self, files: &[PathBuf]) -> Result<MiiList> {
        let miis = files.iter().map(|f| read_file(f)).collect::<Result<Vec<_>>>()?;
        self.change(|database| miis.iter().try_for_each(|m| database.import(m).map(|_| ())))
    }

    /// Writes RFLStoreData: the 74 bytes and their CRC.
    pub fn export(&self, id: &str, file: &Path) -> Result<()> {
        let database = MiiDatabase::load_or_empty(&self.path()?)?;
        let data = database.slot(find(&database, id)?);
        fs::write(file, [&data[..], &crc16(data).to_be_bytes()].concat())?;
        Ok(())
    }
}

fn read_file(file: &Path) -> Result<Data> {
    let bytes = fs::read(file)?;
    let name = file.file_name().unwrap_or_default().to_string_lossy();
    // 74 bytes, or 76 with a checksum.
    ensure!(bytes.len() == mii::SIZE || bytes.len() == mii::SIZE + 2, "{name} is not a Wii Mii file.");
    Ok(bytes[..mii::SIZE].try_into().unwrap())
}

/// What a Wii Mii cannot hold of these fields.
pub fn check(fields: &MiiFields) -> Vec<String> {
    mii::encode(fields, &mut [0; mii::SIZE])
}
