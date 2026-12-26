//! The Wii's Mii database, shared2/menu/FaceLib/RFL_DB.dat: 100 slots of 74 bytes after "RNOD", a hidden database,
//! and a CRC-16/XMODEM over the first 0x1F1DE bytes. The layout matches the runtime's seeder
//! (src/runtime/src/hle/storage/nand_fs.cpp). Bytes this type does not edit are kept as they were.
use crate::config::write_atomic;
use crate::mii::{self, CreateId, Data, MiiFields};
use anyhow::{ensure, Context, Result};
use std::fs;
use std::path::Path;
use std::time::{SystemTime, UNIX_EPOCH};

pub const SLOT_COUNT: usize = 100;
pub const FILE_SIZE: usize = 0xBE6C0;
pub const NAND_PATH: &str = "shared2/menu/FaceLib/RFL_DB.dat";
/// CRC-16 of each Mii that SeedFaceLibDatabase in nand_fs.cpp makes, then of those it made before 26 December 2026.
const STARTER_MIIS: [u16; 12] = [0x146A, 0x1141, 0xE09B, 0xCA0D, 0x50F4, 0xF235,
    0x0DFC, 0x0E5F, 0x633B, 0x8BFE, 0x83E8, 0x996B];
const SLOTS_OFFSET: usize = 4;
const CRC_OFFSET: usize = 0x1F1DE;
const ISOLATION_OFFSET: usize = 0x1CEC;
const HIDDEN_OFFSET: usize = 0x1D00;

pub struct MiiDatabase {
    data: Vec<u8>,
}

impl MiiDatabase {
    pub fn load(path: &Path) -> Result<Self> {
        let data = fs::read(path).with_context(|| format!("{} could not be read", path.display()))?;
        Self::parse(data).with_context(|| format!("{} was left untouched", path.display()))
    }

    pub fn parse(data: Vec<u8>) -> Result<Self> {
        ensure!(data.len() >= CRC_OFFSET + 2 && data.starts_with(b"RNOD"), "This is not a Wii Mii database.");
        ensure!(data[CRC_OFFSET..CRC_OFFSET + 2] == crc16(&data[..CRC_OFFSET]).to_be_bytes(), "The Mii database has a bad checksum.");
        Ok(Self { data })
    }

    pub fn create_empty() -> Self {
        let mut data = vec![0; FILE_SIZE];
        data[..4].copy_from_slice(b"RNOD");
        data[ISOLATION_OFFSET] = 0x80;
        data[HIDDEN_OFFSET..HIDDEN_OFFSET + 4].copy_from_slice(b"RNHD");
        data[HIDDEN_OFFSET + 4..HIDDEN_OFFSET + 8].fill(0xFF); // head and tail: none
        for i in 0..10000 {
            let links = HIDDEN_OFFSET + 8 + i * 12 + 8;
            data[links..links + 4].copy_from_slice(&[0x7F, 0xFF, 0x7F, 0xFF]);
        }
        Self { data }
    }

    pub fn load_or_empty(path: &Path) -> Result<Self> {
        if path.exists() { Self::load(path) } else { Ok(Self::create_empty()) }
    }

    pub fn slot(&self, index: usize) -> &Data {
        assert!(index < SLOT_COUNT);
        self.data[SLOTS_OFFSET + index * mii::SIZE..][..mii::SIZE].try_into().unwrap()
    }

    pub fn slot_mut(&mut self, index: usize) -> &mut Data {
        assert!(index < SLOT_COUNT);
        (&mut self.data[SLOTS_OFFSET + index * mii::SIZE..][..mii::SIZE]).try_into().unwrap()
    }

    pub fn is_used(&self, index: usize) -> bool {
        mii::create_id(self.slot(index)) != [0; 8]
    }

    pub fn used_slots(&self) -> Vec<usize> {
        (0..SLOT_COUNT).filter(|&i| self.is_used(i)).collect()
    }

    /// Whether it has a Mii that somebody made: the game fills a missing database with six starter Miis.
    pub fn has_own_mii(&self) -> bool {
        self.used_slots().into_iter().any(|i| !STARTER_MIIS.contains(&crc16(self.slot(i))))
    }

    pub fn find(&self, id: &CreateId) -> Option<usize> {
        self.used_slots().into_iter().find(|&i| mii::create_id(self.slot(i)) == *id)
    }

    fn free_slot(&self) -> Result<usize> {
        (0..SLOT_COUNT).find(|&i| !self.is_used(i)).context("The Mii database is full (100 Miis).")
    }

    /// Stores a new Mii in the first free slot with a create ID of its own, and returns the slot.
    pub fn add(&mut self, fields: &MiiFields) -> Result<usize> {
        let slot = self.free_slot()?;
        let id = self.new_create_id()?;
        let data = self.slot_mut(slot);
        data.fill(0);
        mii::encode(fields, data);
        mii::set_create_id(data, &id);
        Ok(slot)
    }

    /// Stores a Mii file's exact bytes, with its own ID unless that is missing or already taken.
    pub fn import(&mut self, bytes: &Data) -> Result<usize> {
        let slot = self.free_slot()?;
        let id = mii::create_id(bytes);
        let id = if id == [0; 8] || self.find(&id).is_some() { self.new_create_id()? } else { id };
        let data = self.slot_mut(slot);
        *data = *bytes;
        mii::set_create_id(data, &id);
        Ok(slot)
    }

    /// Changes a Mii in place. Its create ID stays, so game saves still refer to it.
    pub fn update(&mut self, slot: usize, fields: &MiiFields) {
        mii::encode(fields, self.slot_mut(slot));
    }

    pub fn remove(&mut self, slot: usize) {
        self.slot_mut(slot).fill(0);
    }

    /// Writes the file through a temporary one, after copying the old file into the backup folder.
    pub fn save(&mut self, path: &Path, backups: Option<&Path>) -> Result<()> {
        let crc = crc16(&self.data[..CRC_OFFSET]);
        self.data[CRC_OFFSET..CRC_OFFSET + 2].copy_from_slice(&crc.to_be_bytes());
        if let Some(backups) = backups.filter(|_| path.exists()) {
            fs::create_dir_all(backups)?;
            let name = chrono::Local::now().format("RFL_DB_%Y%m%d_%H%M%S_%3f.dat").to_string();
            fs::copy(path, backups.join(name)).context("The backup could not be made; nothing was changed")?;
        }
        write_atomic(path, &self.data)
    }

    fn new_create_id(&self) -> Result<CreateId> {
        // Top bit set = an ordinary Mii; then 28 bits of time; then 4 random bytes standing in for the console.
        const YEAR_2006: u64 = 1_136_073_600;
        let seconds = SystemTime::now().duration_since(UNIX_EPOCH)?.as_secs().saturating_sub(YEAR_2006);
        let time = 0x8000_0000 | (seconds / 4) as u32 & 0x0FFF_FFFF;
        loop {
            let mut id = [0; 8];
            id[..4].copy_from_slice(&time.to_be_bytes());
            getrandom::fill(&mut id[4..]).map_err(|e| anyhow::anyhow!("no random numbers: {e}"))?;
            if self.find(&id).is_none() {
                return Ok(id);
            }
        }
    }
}

pub fn crc16(data: &[u8]) -> u16 {
    data.iter().fold(0, |crc, &b| (0..8).fold(crc ^ (b as u16) << 8,
        |crc, _| if crc & 0x8000 != 0 { crc << 1 ^ 0x1021 } else { crc << 1 }))
}
