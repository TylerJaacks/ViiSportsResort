//! The 74-byte Wii Mii (RFLCharData) and the field set the editor works with. Field names are the editor's
//! (mii-creator's MiiCreatorV4Data), so the bridge can copy them across unchanged.
use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;

pub const SIZE: usize = 74;
const NAME_OFFSET: usize = 2;
const CREATE_ID_OFFSET: usize = 24;
const CREATOR_OFFSET: usize = 54;
const NAME_CHARS: usize = 10;

/// Big-endian bit fields: (byte offset of the 16-bit word, bit position of the field from the top, width).
const BITS: [(&str, usize, u32, u32); 43] = [
    ("gender", 0, 1, 1), ("birthMonth", 0, 2, 4), ("birthDay", 0, 6, 5), ("favoriteColor", 0, 11, 4),
    ("favorite", 0, 15, 1), ("facelineType", 32, 0, 3), ("facelineColor", 32, 3, 3), ("faceTex", 32, 6, 4),
    ("hairType", 34, 0, 7), ("hairColor", 34, 7, 3), ("hairFlip", 34, 10, 1), ("eyebrowType", 36, 0, 5),
    ("eyebrowRotate", 36, 5, 5), ("eyebrowColor", 38, 0, 3), ("eyebrowScale", 38, 3, 4), ("eyebrowY", 38, 7, 5),
    ("eyebrowX", 38, 12, 4), ("eyeType", 40, 0, 6), ("eyeRotate", 40, 6, 5), ("eyeY", 40, 11, 5),
    ("eyeColor", 42, 0, 3), ("eyeScale", 42, 3, 4), ("eyeX", 42, 7, 4), ("noseType", 44, 0, 4),
    ("noseScale", 44, 4, 4), ("noseY", 44, 8, 5), ("mouthType", 46, 0, 5), ("mouthColor", 46, 5, 2),
    ("mouthScale", 46, 7, 4), ("mouthY", 46, 11, 5), ("glassType", 48, 0, 4), ("glassColor", 48, 4, 3),
    ("glassScale", 48, 7, 4), ("glassY", 48, 11, 5), ("mustacheType", 50, 0, 2), ("beardType", 50, 2, 2),
    ("beardColor", 50, 4, 3), ("mustacheScale", 50, 7, 4), ("mustacheY", 50, 11, 5), ("moleType", 52, 0, 1),
    ("moleScale", 52, 1, 4), ("moleY", 52, 5, 5), ("moleX", 52, 10, 5),
];

/// Valid ranges on the Wii, for fields that are not colours.
const RANGES: [(&str, i64, i64); 38] = [
    ("gender", 0, 1), ("birthMonth", 0, 12), ("birthDay", 0, 31), ("favoriteColor", 0, 11), ("favorite", 0, 1),
    ("height", 0, 127), ("build", 0, 127), ("facelineType", 0, 7), ("facelineColor", 0, 5), ("hairType", 0, 71),
    ("hairFlip", 0, 1), ("eyebrowType", 0, 23), ("eyebrowRotate", 0, 11), ("eyebrowScale", 0, 8),
    ("eyebrowY", 3, 18), ("eyebrowX", 0, 12), ("eyeType", 0, 47), ("eyeRotate", 0, 7), ("eyeY", 0, 18),
    ("eyeScale", 0, 7), ("eyeX", 0, 12), ("noseType", 0, 11), ("noseScale", 0, 8), ("noseY", 0, 18),
    ("mouthType", 0, 23), ("mouthScale", 0, 8), ("mouthY", 0, 18), ("glassType", 0, 8), ("glassScale", 0, 7),
    ("glassY", 0, 20), ("mustacheType", 0, 3), ("beardType", 0, 3), ("mustacheScale", 0, 8), ("mustacheY", 0, 16),
    ("moleType", 0, 1), ("moleScale", 0, 8), ("moleY", 0, 30), ("moleX", 0, 16),
];

/// Wii face texture index -> (editor makeup, editor wrinkles).
const FACE_TEX: [(i64, i64); 12] =
    [(0, 0), (1, 0), (6, 0), (9, 0), (0, 5), (0, 2), (0, 3), (0, 7), (0, 8), (10, 0), (0, 9), (0, 11)];

/// Editor colour numbers for each Wii colour index.
fn colors(name: &str) -> Option<&'static [i64]> {
    Some(match name {
        "hairColor" | "eyebrowColor" | "beardColor" => &[8, 1, 2, 3, 4, 5, 6, 7],
        "eyeColor" => &[8, 9, 10, 11, 12, 13],
        "mouthColor" => &[19, 20, 21],
        "glassColor" => &[8, 14, 15, 16, 17, 18],
        _ => return None,
    })
}

/// Editor fields of one Mii: two strings and numbers by name (absent means 0).
#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
pub struct MiiFields {
    pub nickname: String,
    pub creator: String,
    pub numbers: BTreeMap<String, i64>,
}

impl MiiFields {
    pub fn get(&self, name: &str) -> i64 {
        self.numbers.get(name).copied().unwrap_or(0)
    }
    pub fn set(&mut self, name: &str, value: i64) {
        self.numbers.insert(name.into(), value);
    }
}

pub type Data = [u8; SIZE];

pub fn decode(data: &Data) -> MiiFields {
    let mut fields = MiiFields {
        nickname: read_name(data, NAME_OFFSET),
        creator: read_name(data, CREATOR_OFFSET),
        ..Default::default()
    };
    fields.set("height", data[22].into());
    fields.set("build", data[23].into());
    for (name, word, pos, width) in BITS {
        let value = (read_word(data, word) >> (16 - pos - width)) & ((1 << width) - 1);
        if name == "faceTex" {
            let (make, wrinkle) = FACE_TEX.get(value as usize).copied().unwrap_or_default();
            fields.set("facelineMake", make);
            fields.set("facelineWrinkle", wrinkle);
        } else if let Some(colors) = colors(name) {
            fields.set(name, *colors.get(value as usize).unwrap_or(&colors[0]));
        } else {
            fields.set(name, value.into());
        }
    }
    fields
}

/// Writes the fields over an existing entry, keeping its create ID and the bits the editor does not know. Anything
/// a Wii Mii cannot hold is replaced, and named in the returned warnings.
pub fn encode(fields: &MiiFields, data: &mut Data) -> Vec<String> {
    let mut warnings = Vec::new();
    for aspect in ["eyeAspect", "eyebrowAspect", "mouthAspect"] {
        if fields.numbers.get(aspect).is_some_and(|&stretch| stretch != 3) {
            warnings.push(format!("{aspect}: the Wii cannot stretch parts"));
        }
    }
    write_name(data, NAME_OFFSET, &fields.nickname, "name", &mut warnings);
    write_name(data, CREATOR_OFFSET, &fields.creator, "creator", &mut warnings);
    data[22] = in_range(fields, "height", &mut warnings) as u8;
    data[23] = in_range(fields, "build", &mut warnings) as u8;
    for (name, word, pos, width) in BITS {
        let value = if name == "faceTex" {
            face_tex(fields.get("facelineMake"), fields.get("facelineWrinkle"), &mut warnings)
        } else if let Some(colors) = colors(name) {
            let color = fields.get(name);
            colors.iter().position(|&c| c == color).unwrap_or_else(|| {
                warnings.push(format!("{name}: colour {color} does not exist on the Wii"));
                0
            })
        } else {
            in_range(fields, name, &mut warnings) as usize
        } as u16;
        let shift = 16 - pos - width;
        let mask = ((1u16 << width) - 1) << shift;
        let word_value = (read_word(data, word) & !mask) | ((value << shift) & mask);
        write_word(data, word, word_value);
    }
    warnings
}

/// The faces of the runtime's Player 1 and Player 2 (kStarterMiis in nand_fs.cpp), male and female.
const PLAIN_FACES: [[(&str, i64); 24]; 2] = [
    [
        ("facelineType", 2), ("facelineColor", 0), ("hairType", 45), ("hairColor", 1), ("eyebrowType", 6), ("eyebrowRotate", 6),
        ("eyebrowColor", 1), ("eyebrowScale", 4), ("eyebrowY", 10), ("eyebrowX", 2), ("eyeType", 3), ("eyeRotate", 4),
        ("eyeColor", 9), ("eyeScale", 4), ("eyeY", 12), ("eyeX", 2), ("noseType", 4), ("noseScale", 4), ("noseY", 9),
        ("mouthType", 12), ("mouthColor", 19), ("mouthScale", 4), ("mouthY", 13), ("glassY", 10),
    ],
    [
        ("facelineType", 1), ("facelineColor", 1), ("hairType", 9), ("hairColor", 2), ("eyebrowType", 1), ("eyebrowRotate", 6),
        ("eyebrowColor", 2), ("eyebrowScale", 4), ("eyebrowY", 11), ("eyebrowX", 2), ("eyeType", 12), ("eyeRotate", 4),
        ("eyeColor", 8), ("eyeScale", 4), ("eyeY", 13), ("eyeX", 2), ("noseType", 1), ("noseScale", 3), ("noseY", 10),
        ("mouthType", 8), ("mouthColor", 20), ("mouthScale", 4), ("mouthY", 14), ("glassY", 11),
    ],
];

/// A Mii with an ordinary face, for people without the editor.
pub fn plain(name: &str, female: bool, color: i64) -> MiiFields {
    let mut fields = MiiFields { nickname: name.into(), ..decode(&[0; SIZE]) };
    for (field, value) in PLAIN_FACES[usize::from(female)] {
        fields.set(field, value);
    }
    // Sizes and places of what it does not wear, for when the editor adds it.
    for (field, value) in [("height", 64), ("build", 64), ("glassScale", 4), ("mustacheScale", 4), ("mustacheY", 10),
        ("moleScale", 4), ("moleY", 16), ("moleX", 4)]
    {
        fields.set(field, value);
    }
    fields.set("gender", female.into());
    fields.set("favoriteColor", color);
    fields
}

pub type CreateId = [u8; 8];

pub fn create_id(data: &Data) -> CreateId {
    data[CREATE_ID_OFFSET..CREATE_ID_OFFSET + 8].try_into().unwrap()
}

pub fn set_create_id(data: &mut Data, id: &CreateId) {
    data[CREATE_ID_OFFSET..CREATE_ID_OFFSET + 8].copy_from_slice(id);
}

fn in_range(fields: &MiiFields, name: &str, warnings: &mut Vec<String>) -> i64 {
    let &(_, min, max) = RANGES.iter().find(|r| r.0 == name).unwrap();
    let value = fields.get(name);
    if (min..=max).contains(&value) {
        return value;
    }
    warnings.push(format!("{name}: {value} is outside the Wii's {min}-{max}"));
    // A part number has no "nearest" part; a position or size does.
    if name.ends_with("Type") || name.ends_with("Color") { min } else { value.clamp(min, max) }
}

fn face_tex(make: i64, wrinkle: i64, warnings: &mut Vec<String>) -> usize {
    let find = |test: &dyn Fn(&(i64, i64)) -> bool| FACE_TEX.iter().position(test);
    if let Some(exact) = find(&|t| *t == (make, wrinkle)) {
        return exact;
    }
    warnings.push("The Wii has one face feature: makeup and wrinkles cannot be combined like this".into());
    find(&|t| wrinkle != 0 && t.1 == wrinkle).or_else(|| find(&|t| t.0 == make)).unwrap_or(0)
}

fn read_word(data: &Data, offset: usize) -> u16 {
    u16::from_be_bytes([data[offset], data[offset + 1]])
}

fn write_word(data: &mut Data, offset: usize, value: u16) {
    data[offset..offset + 2].copy_from_slice(&value.to_be_bytes());
}

fn read_name(data: &Data, offset: usize) -> String {
    let units: Vec<u16> = (0..NAME_CHARS).map(|i| read_word(data, offset + i * 2)).take_while(|&c| c != 0).collect();
    String::from_utf16_lossy(&units)
}

fn write_name(data: &mut Data, offset: usize, value: &str, what: &str, warnings: &mut Vec<String>) {
    // Unchanged: keep the bytes, which may hold something a string cannot.
    if read_name(data, offset) == value {
        return;
    }
    let mut units: Vec<u16> = value.encode_utf16().collect();
    if units.len() > NAME_CHARS {
        warnings.push(format!("The {what} was cut to {NAME_CHARS} characters"));
        // Not through the middle of a surrogate pair.
        units.truncate(if (0xD800..0xDC00).contains(&units[NAME_CHARS - 1]) { NAME_CHARS - 1 } else { NAME_CHARS });
    }
    units.resize(NAME_CHARS, 0);
    for (i, unit) in units.into_iter().enumerate() {
        write_word(data, offset + i * 2, unit);
    }
}
