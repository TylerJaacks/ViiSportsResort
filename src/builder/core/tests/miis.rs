use std::fs;
use viisports_core::mii::{self, MiiFields, SIZE};
use viisports_core::mii_db::{crc16, MiiDatabase, FILE_SIZE, SLOT_COUNT};

const LARGEST: [(&str, i64); 43] = [
    ("gender", 1), ("birthMonth", 12), ("birthDay", 31), ("favoriteColor", 11), ("favorite", 1), ("height", 127), ("build", 5),
    ("facelineType", 7), ("facelineColor", 5), ("facelineWrinkle", 8), ("hairType", 71), ("hairColor", 8), ("hairFlip", 1),
    ("eyebrowType", 23), ("eyebrowRotate", 11), ("eyebrowColor", 7), ("eyebrowScale", 8), ("eyebrowY", 18), ("eyebrowX", 12),
    ("eyeType", 47), ("eyeRotate", 7), ("eyeY", 18), ("eyeColor", 13), ("eyeScale", 7), ("eyeX", 12), ("noseType", 11),
    ("noseScale", 8), ("noseY", 18), ("mouthType", 23), ("mouthColor", 21), ("mouthScale", 8), ("mouthY", 18), ("glassType", 8),
    ("glassColor", 18), ("glassScale", 7), ("glassY", 20), ("mustacheType", 3), ("beardType", 3), ("beardColor", 3),
    ("mustacheScale", 8), ("mustacheY", 16), ("moleType", 1), ("moleScale", 8),
];

fn sample() -> MiiFields {
    let mut fields = MiiFields { nickname: "Test".into(), creator: "Tester".into(), ..Default::default() };
    LARGEST.iter().chain(&[("moleY", 30), ("moleX", 16)]).for_each(|(name, value)| fields.set(name, *value));
    fields
}

#[test]
fn every_field_survives_encoding_at_its_largest_value() {
    let mut data = [0; SIZE];
    assert!(mii::encode(&sample(), &mut data).is_empty());
    let back = mii::decode(&data);
    assert_eq!((back.nickname.as_str(), back.creator.as_str()), ("Test", "Tester"));
    for (name, value) in &sample().numbers {
        assert_eq!(back.get(name), *value, "{name}");
    }
    assert_eq!(back.get("facelineMake"), 0);
}

#[test]
fn reencoding_a_decoded_mii_keeps_every_byte() {
    let mut data = [0; SIZE];
    mii::encode(&sample(), &mut data);
    data[0] |= 0x80; // padding bit
    data[33] |= 0x07; // local-only and type bits
    data[37] |= 0x3F; // eyebrow padding
    data[24] = 0x80;
    data[31] = 0x42;
    data[2..4].copy_from_slice(&[0xD8, 0x00]); // half a surrogate pair, which no string can hold
    let mut copy = data;
    mii::encode(&mii::decode(&data), &mut copy);
    assert_eq!(data, copy);
}

#[test]
fn parts_the_wii_does_not_have_are_replaced_and_reported() {
    let mut fields = sample();
    fields.set("hairType", 120);
    fields.set("eyeColor", 50);
    fields.nickname = "ABCDEFGHIJKL".into();
    let mut data = [0; SIZE];
    assert_eq!(mii::encode(&fields, &mut data).len(), 3);
    assert_eq!(mii::decode(&data).get("hairType"), 0);
    assert_eq!(mii::decode(&data).nickname, "ABCDEFGHIJ");
}

#[test]
fn crc_matches_the_standard_check_value() {
    assert_eq!(crc16(b"123456789"), 0x31C3);
}

#[test]
fn add_update_remove_round_trips_through_the_file() {
    let temp = tempfile::tempdir().unwrap();
    let path = temp.path().join("RFL_DB.dat");
    let backups = temp.path().join("backups");
    let mut db = MiiDatabase::create_empty();
    assert!(db.used_slots().is_empty());
    let (first, second) = (db.add(&sample()).unwrap(), db.add(&sample()).unwrap());
    assert_ne!(mii::create_id(db.slot(first)), mii::create_id(db.slot(second)));
    db.save(&path, None).unwrap();
    assert_eq!(fs::metadata(&path).unwrap().len() as usize, FILE_SIZE);

    let mut loaded = MiiDatabase::load(&path).unwrap();
    let id = mii::create_id(loaded.slot(first));
    loaded.update(first, &MiiFields { nickname: "Renamed".into(), ..sample() });
    loaded.remove(second);
    loaded.save(&path, Some(&backups)).unwrap();

    let again = MiiDatabase::load(&path).unwrap();
    assert_eq!(again.used_slots(), [first]);
    assert_eq!(mii::create_id(again.slot(first)), id);
    assert_eq!(mii::decode(again.slot(first)).nickname, "Renamed");
    assert_eq!(fs::read_dir(&backups).unwrap().count(), 1);
}

#[test]
fn importing_keeps_the_id_unless_it_is_taken() {
    let mut db = MiiDatabase::create_empty();
    let mut bytes = [0; SIZE];
    mii::encode(&sample(), &mut bytes);
    mii::set_create_id(&mut bytes, &[0x80, 1, 2, 3, 4, 5, 6, 7]);
    let first = db.import(&bytes).unwrap();
    assert_eq!(db.slot(first), &bytes);
    let second = db.import(&bytes).unwrap();
    assert_ne!(mii::create_id(db.slot(second)), mii::create_id(&bytes));
    assert_eq!(mii::decode(db.slot(second)), mii::decode(&bytes));
}

#[test]
fn a_damaged_database_is_refused() {
    let temp = tempfile::tempdir().unwrap();
    let path = temp.path().join("RFL_DB.dat");
    MiiDatabase::create_empty().save(&path, None).unwrap();
    let mut bytes = fs::read(&path).unwrap();
    bytes[100] ^= 1;
    fs::write(&path, bytes).unwrap();
    assert!(MiiDatabase::load(&path).is_err());
}

#[test]
fn a_database_holds_one_hundred_miis() {
    let mut db = MiiDatabase::create_empty();
    (0..SLOT_COUNT).for_each(|_| { db.add(&sample()).unwrap(); });
    assert!(db.add(&sample()).is_err());
}
