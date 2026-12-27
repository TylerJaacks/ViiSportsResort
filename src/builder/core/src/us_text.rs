//! American English text for the PAL game, from the user's own NTSC-U disc. The same as tools/make_us_text.py, which
//! gives the same file, but without Python: decomp-toolkit reads the one file that is needed from the disc.
use anyhow::{ensure, Context, Result};
use sha2::Digest;
use std::collections::HashMap;

/// Kept from the American disc, so that newer hints or rules can go in without it.
pub const KEPT_FILE: &str = "build/builder/us-message.carc";
pub const REVISION_FILE: &str = "build/builder/us-text.txt";

/// Changes with this file, so with everything that decides what the new text is.
pub fn revision() -> String {
    format!("{:x}", sha2::Sha256::digest(include_bytes!("us_text.rs")))
}

pub const DISC_ID: &[u8] = b"RZTE01";
/// In the American disc, and in the extracted PAL one.
pub const US_FILE: &str = "files/US/Message/message.carc";
pub const PAL_FILE: &str = "files/EN/Message/message.carc";
/// What the game uses instead of the PAL file, if [game] us_text is on.
pub const OUT_FILE: &str = "text_us/EN/Message/message.carc";

/// Hints that describe a Wii Remote motion the VR game replaced with the real one (\u{e043} is the B button picture).
const VR_TEXT: [(u32, &str); 4] = [
    (0xb15832, "Reach out to the rack and\npress \u{e043} to grab a ball."),
    (0xb15833, "Throw the ball at the\nhoop and let go of\n\u{e043} to shoot."),
    (0xb15834, "Throw it up in a high arc,\njust like a real ball.\nNice and easy!"),
    (0xb15835, "Press \u{e043} to take a ball,\nthen throw it and\nlet go to shoot!"),
];

/// The PAL file with the American text in it, and how many messages that changed. PAL wording or codes are kept where
/// the PAL game needs them.
pub fn convert(pal: &[u8], us: &[u8]) -> Result<(Vec<u8>, usize)> {
    let (pal, us) = (Messages::read(pal).context("The PAL text")?, Messages::read(us).context("The American text")?);
    ensure!(pal.ids == us.ids && pal.attributes == us.attributes, "The two versions do not hold the same messages.");
    let text = merge(&pal, &us)?;
    let packed = pal.rebuild(&text)?;
    ensure!(Messages::read(&packed)?.text == text, "The new text could not be read back.");
    let changed = text.iter().filter(|(id, t)| pal.text[id] != **t).count();
    Ok((packed, changed))
}

fn part(data: &[u8], from: usize, length: usize) -> Result<&[u8]> {
    from.checked_add(length).and_then(|end| data.get(from..end)).context("the file is damaged")
}
fn be32(data: &[u8], at: usize) -> Result<usize> {
    Ok(u32::from_be_bytes(part(data, at, 4)?.try_into()?) as usize)
}
fn be16(data: &[u8], at: usize) -> Result<usize> {
    Ok(u16::from_be_bytes(part(data, at, 2)?.try_into()?) as usize)
}
fn byte(data: &[u8], at: usize) -> Result<usize> {
    Ok(part(data, at, 1)?[0] as usize)
}

fn utf16(text: &str) -> Vec<u8> {
    text.encode_utf16().flat_map(u16::to_be_bytes).collect()
}

type Text = HashMap<u32, Vec<u8>>;

/// A message file (BMG) and the archive that holds nothing else.
struct Messages {
    archive: Vec<u8>,
    /// Where the archive names the file's size, and where the file starts.
    entry: usize,
    start: usize,
    head: Vec<u8>,
    info: Vec<u8>,
    id_section: Vec<u8>,
    ids: Vec<u32>,
    attributes: Vec<Vec<u8>>,
    text: Text,
}

impl Messages {
    fn read(carc: &[u8]) -> Result<Self> {
        let archive = unpack(carc)?;
        let root = be32(&archive, 4)?;
        ensure!(be32(&archive, root + 8)? == 2, "one file was expected in the archive");
        let entry = root + 12;
        let start = be32(&archive, entry + 4)?;
        let file = part(&archive, start, be32(&archive, entry + 8)?)?;
        let mut sections = HashMap::new();
        let mut at = 0x20;
        while at + 8 <= file.len() && [b"INF1", b"DAT1", b"MID1"].iter().any(|t| &file[at..at + 4] == *t) {
            let length = be32(file, at + 4)?;
            ensure!(length >= 8, "the file is damaged");
            sections.insert(file[at..at + 4].to_vec(), part(file, at, length)?[8..].to_vec());
            at += length;
        }
        let mut section = |name: &[u8]| sections.remove(name).context("a part of the messages is missing");
        let (info, data, id_section) = (section(b"INF1")?, section(b"DAT1")?, section(b"MID1")?);
        let (count, size) = (be16(&info, 0)?, be16(&info, 2)?);
        ensure!(size >= 4, "the file is damaged");
        let (mut ids, mut attributes, mut text) = (Vec::new(), Vec::new(), Text::new());
        for k in 0..count {
            let id = be32(&id_section, 8 + 4 * k)? as u32;
            let from = be32(&info, 8 + k * size)?;
            let mut end = from;
            while part(&data, end, 2)? != [0, 0] {
                end += if data[end..end + 2] == [0, 0x1a] { byte(&data, end + 2)?.max(2) } else { 2 };
            }
            ids.push(id);
            attributes.push(part(&info, 12 + k * size, size - 4)?.to_vec());
            text.insert(id, data[from..end].to_vec());
        }
        Ok(Self { head: part(file, 0, 0x20)?.to_vec(), entry, start, info, id_section, ids, attributes, text, archive })
    }

    fn rebuild(&self, text: &Text) -> Result<Vec<u8>> {
        let mut data = vec![0, 0];
        let mut places = HashMap::from([(&[][..], 0u32)]);
        let mut info = self.info[..8].to_vec();
        for (id, attributes) in self.ids.iter().zip(&self.attributes) {
            let message = text[id].as_slice();
            let place = *places.entry(message).or_insert_with(|| {
                let place = data.len() as u32;
                data.extend_from_slice(message);
                data.extend([0, 0]);
                place
            });
            info.extend(place.to_be_bytes());
            info.extend(attributes);
        }
        let mut file = self.head.clone();
        for (name, mut section) in [(b"INF1", info), (b"DAT1", data), (b"MID1", self.id_section.clone())] {
            section.resize((section.len() + 8).next_multiple_of(32) - 8, 0);
            file.extend(name);
            file.extend((section.len() as u32 + 8).to_be_bytes());
            file.extend(section);
        }
        let size = (file.len() as u32).to_be_bytes();
        file[8..12].copy_from_slice(&size);
        let mut archive = self.archive[..self.start].to_vec();
        archive.extend(file);
        archive[self.entry + 8..self.entry + 12].copy_from_slice(&size);
        Ok(pack(&archive))
    }
}

/// The control codes of a message (0x1A, length, data) without colour (FF) and pause (05) codes.
fn codes(text: &[u8]) -> Result<Vec<&[u8]>> {
    let (mut found, mut at) = (Vec::new(), 0);
    while at < text.len() {
        if text[at..].starts_with(&[0, 0x1a]) {
            let length = byte(text, at + 2)?;
            ensure!(length >= 4, "a message is damaged");
            let code = part(text, at, length)?;
            if !matches!(code[3], 0xFF | 0x05) {
                found.push(code);
            }
            at += length;
        } else {
            at += 2;
        }
    }
    Ok(found)
}

fn sorted<'a>(codes: &[&'a [u8]]) -> Vec<&'a [u8]> {
    let mut codes = codes.to_vec();
    codes.sort();
    codes
}

fn replace(text: &[u8], from: &[u8], to: &[u8]) -> Vec<u8> {
    let (mut out, mut at) = (Vec::new(), 0);
    while at < text.len() {
        if text[at..].starts_with(from) {
            out.extend(to);
            at += from.len();
        } else {
            out.push(text[at]);
            at += 1;
        }
    }
    out
}

/// Whether a message shows a "#". What follows a control code on the same line does not count: it may be its data.
fn shows_number_sign(text: &[u8]) -> bool {
    let units: Vec<_> = text.chunks_exact(2).map(|u| u16::from_be_bytes([u[0], u[1]])).collect();
    units.split(|u| *u == u16::from(b'\n')).any(|line| line.iter().take_while(|u| **u != 0x1a).any(|u| *u == u16::from(b'#')))
}

fn merge(pal: &Messages, us: &Messages) -> Result<Text> {
    let has_number_sign = pal.text.values().any(|t| shows_number_sign(t));
    let mut out = Text::new();
    for id in &pal.ids {
        let (old, new) = (&pal.text[id], &us.text[id]);
        let (a, b) = (codes(old)?, codes(new)?);
        let mut text = new.clone();
        // Unit labels (ft., yd., mph) are taken over too: the runtime turns on the game's American conversions in both
        // golf games, and elsewhere the American game shows the same numbers under its own labels.
        if b.len() == a.len() + 1 && new.starts_with(&[b[0], &utf16(" ")].concat()) && sorted(&b[1..]) == sorted(&a) {
            text.drain(..b[0].len() + 2); // American hints start with a number the PAL game does not give
        } else if sorted(&a) != sorted(&b) {
            text = if a.len() == 1 && b.len() == 1 {
                replace(new, b[0], a[0]) // another slot for the same name
            } else {
                old.clone()
            };
        }
        if !has_number_sign {
            text = replace(&text, &utf16("#"), &utf16("No. ")); // no PAL text uses it, so the font may not have it
        }
        if let Some((_, hint)) = VR_TEXT.iter().find(|h| h.0 == *id) {
            text = utf16(hint);
        }
        ensure!(sorted(&codes(&text)?) == sorted(&a), "Message {id:#x}: the codes do not match.");
        out.insert(*id, text);
    }
    Ok(out)
}

/// Yaz0, the game's own compression.
fn unpack(data: &[u8]) -> Result<Vec<u8>> {
    ensure!(data.starts_with(b"Yaz0"), "the file is not compressed text");
    let length = be32(data, 4)?;
    ensure!(length <= 16 << 20, "the file is damaged");
    let (mut out, mut at) = (Vec::with_capacity(length), 16);
    while out.len() < length {
        let flags = byte(data, at)?;
        at += 1;
        for bit in 0..8 {
            if out.len() >= length {
                break;
            }
            if flags & (0x80 >> bit) != 0 {
                out.push(byte(data, at)? as u8);
                at += 1;
                continue;
            }
            let pair = be16(data, at)?;
            at += 2;
            let count = if pair >> 12 == 0 {
                at += 1;
                byte(data, at - 1)? + 0x12
            } else {
                (pair >> 12) + 2
            };
            let from = out.len().checked_sub((pair & 0xFFF) + 1).context("the file is damaged")?;
            for k in from..from + count {
                out.push(out[k]);
            }
        }
    }
    Ok(out)
}

fn pack(data: &[u8]) -> Vec<u8> {
    let mut out = b"Yaz0".to_vec();
    out.extend((data.len() as u32).to_be_bytes());
    out.extend([0; 8]);
    let mut seen: HashMap<&[u8], Vec<usize>> = HashMap::new();
    let mut at = 0;
    while at < data.len() {
        let flags = out.len();
        out.push(0);
        for bit in 0..8 {
            if at >= data.len() {
                break;
            }
            let (mut best, mut place) = (0, 0);
            let earlier = data.get(at..at + 3).and_then(|key| seen.get(key)).map_or(&[][..], Vec::as_slice);
            for from in earlier.iter().rev().take(48).copied().take_while(|from| at - from <= 0x1000) {
                let same = (0..0x111).take_while(|k| at + k < data.len() && data[from + k] == data[at + k]).count();
                if same > best {
                    (best, place) = (same, from);
                }
            }
            if best >= 3 {
                let distance = at - place - 1;
                if best >= 0x12 {
                    out.extend([(distance >> 8) as u8, distance as u8, (best - 0x12) as u8]);
                } else {
                    out.extend([((best - 2) << 4 | distance >> 8) as u8, distance as u8]);
                }
            } else {
                out[flags] |= 0x80 >> bit;
                out.push(data[at]);
                best = 1;
            }
            for k in at..at + best {
                if let Some(key) = data.get(k..k + 3) {
                    seen.entry(key).or_default().push(k);
                }
            }
            at += best;
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    /// An archive with these messages. A message's attribute is the low byte of its number.
    fn archive(messages: &[(u32, Vec<u8>)]) -> Vec<u8> {
        let mut head = b"U\xAA8-".to_vec();
        for value in [0x20u32, 0, 0, 0, 0, 0, 0, 0x0100_0000, 0, 2, 0, 0x40, 0, 0, 0] {
            head.extend(value.to_be_bytes());
        }
        let info = [&(messages.len() as u16).to_be_bytes()[..], &8u16.to_be_bytes(), &[0; 4]].concat();
        let id_section = [vec![0; 8], messages.iter().flat_map(|m| m.0.to_be_bytes()).collect()].concat();
        let file = Messages {
            archive: head, entry: 0x2C, start: 0x40, head: vec![0; 0x20], info, id_section, ids: messages.iter().map(|m| m.0).collect(),
            attributes: messages.iter().map(|m| vec![0, 0, 0, m.0 as u8]).collect(), text: Text::new(),
        };
        file.rebuild(&messages.iter().cloned().collect()).unwrap()
    }

    const NAME: &[u8] = &[0, 0x1a, 6, 2, 0, 1];
    const OTHER_NAME: &[u8] = &[0, 0x1a, 6, 2, 0, 9];
    const NUMBER: &[u8] = &[0, 0x1a, 6, 3, 0, 0];

    #[test]
    fn american_words_go_in_and_the_pal_games_codes_stay() {
        let with = |code: &[u8], text: &str| [code, &utf16(text)].concat();
        let pal = archive(&[(1, utf16("Colour")), (2, with(NAME, " wins")), (3, utf16("Hold it")), (4, with(NAME, " and more")),
            (5, utf16("Player 1")), (0xb15832, utf16("Shake it"))]);
        let us = archive(&[(1, utf16("Color")), (2, with(OTHER_NAME, " won")), (3, [NUMBER, &utf16(" Hold on")].concat()),
            (4, with(NAME, &format!("{}!", "x".repeat(400)))), (5, utf16("Player #1")), (0xb15832, utf16("Shake"))]);
        let (packed, changed) = convert(&pal, &us).unwrap();
        let text = Messages::read(&packed).unwrap().text;
        assert_eq!(text[&1], utf16("Color"));
        assert_eq!(text[&2], with(NAME, " won"));
        assert_eq!(text[&3], utf16("Hold on"));
        assert_eq!(text[&4], with(NAME, &format!("{}!", "x".repeat(400))));
        assert_eq!(text[&5], utf16("Player No. 1"));
        assert_eq!(text[&0xb15832], utf16(VR_TEXT[0].1));
        assert_eq!(changed, 6);
    }

    #[test]
    fn other_or_damaged_text_is_refused() {
        let pal = archive(&[(1, utf16("Colour")), (2, utf16("Two"))]);
        assert!(convert(&pal, &archive(&[(1, utf16("Color"))])).is_err());
        assert!(convert(&pal, b"Yaz0").is_err());
        for end in (0..pal.len() - 1).step_by(7) {
            assert!(convert(&pal, &pal[..end]).is_err());
        }
    }

    /// Both make the same file, so both must have the same hints.
    #[test]
    fn the_script_has_the_same_hints() {
        let script = include_str!("../../../../tools/make_us_text.py");
        for (id, hint) in VR_TEXT {
            let line = format!("{id:#x}: \"{}\",", hint.replace('\n', "\\n").replace('\u{e043}', "\\ue043"));
            assert!(script.contains(&line), "{line}");
        }
    }
}
