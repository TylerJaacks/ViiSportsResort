use std::fs;
use viisports_core::launcher::needs_mii;
use viisports_core::mii;
use viisports_core::mii_db::MiiDatabase;
use viisports_core::miis::Miis;
use viisports_core::quest::pick_device;
use viisports_core::saves::{Saves, SAVE};
use viisports_core::Workspace;

/// A file laid out like Sports2.dat, with this progress in it.
fn save(progress: u8) -> Vec<u8> {
    let mut data = vec![progress; 100];
    let mut crc = flate2::Crc::new();
    crc.update(&data[16..80]);
    data[..8].copy_from_slice(b"WSP2\0\x01\0\x01");
    data[8..12].copy_from_slice(&80u32.to_be_bytes());
    data[12..16].copy_from_slice(&crc.sum().to_be_bytes());
    data
}

fn workspace() -> (tempfile::TempDir, Workspace) {
    let temp = tempfile::tempdir().unwrap();
    let ws = Workspace::new(temp.path()).unwrap();
    fs::create_dir_all(ws.game_out()).unwrap();
    fs::write(ws.game_exe(), "").unwrap();
    (temp, ws)
}

fn put(ws: &Workspace, data: &[u8]) {
    let path = ws.nand_file(SAVE).unwrap();
    fs::create_dir_all(path.parent().unwrap()).unwrap();
    fs::write(path, data).unwrap();
}

#[test]
fn a_restore_brings_back_the_save_and_the_miis_and_keeps_what_it_replaced() {
    let (_temp, ws) = workspace();
    let (saves, miis) = (Saves { ws: &ws }, Miis { ws: &ws, quest: false });
    assert!(saves.back_up(false).is_err(), "nothing to back up");
    miis.quick("First", false, 5).unwrap();
    put(&ws, &save(1));
    saves.back_up(false).unwrap();
    let first = saves.backups().unwrap().remove(0);
    assert!(!first.quest && !first.automatic);

    miis.quick("Second", true, 3).unwrap();
    put(&ws, &save(2));
    saves.restore(&first.name, false).unwrap();
    assert_eq!(fs::read(ws.nand_file(SAVE).unwrap()).unwrap(), save(1));
    assert_eq!(miis.list().unwrap().miis.len(), 1);

    let automatic = saves.backups().unwrap().into_iter().find(|b| b.automatic).unwrap();
    saves.restore(&automatic.name, false).unwrap();
    assert_eq!(fs::read(ws.nand_file(SAVE).unwrap()).unwrap(), save(2));
    assert_eq!(miis.list().unwrap().miis.len(), 2);
}

#[test]
fn damaged_saves_and_backups_are_refused() {
    let (_temp, ws) = workspace();
    let saves = Saves { ws: &ws };
    Miis { ws: &ws, quest: false }.quick("Me", false, 0).unwrap();
    put(&ws, &save(1));
    saves.back_up(false).unwrap();
    let good = saves.backups().unwrap().remove(0).name;

    let mut bad = save(1);
    bad[50] ^= 1;
    put(&ws, &bad);
    assert!(saves.back_up(false).is_err());
    // A good backup still replaces a damaged save, which is kept as it is.
    saves.restore(&good, false).unwrap();
    let kept = saves.backups().unwrap().into_iter().find(|b| b.automatic).unwrap().name;
    assert!(saves.restore(&kept, false).is_err());

    let file = ws.save_backups().join(&good);
    let bytes = fs::read(&file).unwrap();
    fs::write(&file, &bytes[..bytes.len() / 2]).unwrap();
    assert!(saves.restore(&good, false).is_err());
    assert!(saves.restore("../../secret.zip", false).is_err());
    assert_eq!(fs::read(ws.nand_file(SAVE).unwrap()).unwrap(), save(1));
}

#[test]
fn the_starter_miis_do_not_count_as_your_own() {
    let (_temp, ws) = workspace();
    assert!(needs_mii(&ws), "no database yet");
    // Player 4 as SeedFaceLibDatabase makes it.
    let bytes = "40040050006C0061007900650072002000340000000040408001000456535204080422C0\
        410068B2486D68403350188E008B008A240800560069006900530070006F0072007400730000";
    let starter: mii::Data = std::array::from_fn(|i| u8::from_str_radix(&bytes[i * 2..i * 2 + 2], 16).unwrap());
    let mut database = MiiDatabase::create_empty();
    let slot = database.import(&starter).unwrap();
    database.save(&ws.mii_database().unwrap(), None).unwrap();
    assert!(needs_mii(&ws));

    // Changing a starter Mii makes it your own.
    database.update(slot, &mii::MiiFields { nickname: "Me".into(), ..mii::decode(&starter) });
    database.save(&ws.mii_database().unwrap(), None).unwrap();
    assert!(!needs_mii(&ws));
}

#[test]
fn a_nand_named_in_the_settings_is_used() {
    let (temp, ws) = workspace();
    fs::create_dir_all(ws.user_data()).unwrap();
    let named = temp.path().join("My Wii");
    fs::write(ws.config_path(), format!("[paths]\nnand_root = {:?} # mine\n", named.to_str().unwrap())).unwrap();
    assert_eq!(ws.nand().unwrap(), named);
}

#[test]
fn a_cable_comes_before_wifi() {
    let list = "List of devices attached\n10.0.0.2:5555\tdevice\nABC\tdevice\n";
    assert_eq!(pick_device(list).unwrap(), "ABC");
    assert_eq!(pick_device("List of devices attached\n10.0.0.2:5555\tdevice").unwrap(), "10.0.0.2:5555");
    assert!(pick_device("List of devices attached\nABC\tunauthorized").unwrap_err().to_string().contains("allow"));
    assert!(pick_device("List of devices attached").is_err());
}
