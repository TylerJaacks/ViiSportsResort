//! Puts files into an Android app and signs it, without Java or Android's tools: APK Signature Scheme v2, which every
//! system that the app supports accepts on its own.
use crate::config::write_atomic;
use anyhow::{ensure, Context, Result};
use p12_keystore::{Certificate, KeyStore, KeyStoreEntry, Pkcs12ImportPolicy, PrivateKey, PrivateKeyChain};
use rsa::pkcs1v15::{Signature, SigningKey};
use rsa::pkcs8::{DecodePrivateKey, EncodePrivateKey, EncodePublicKey};
use rsa::signature::{SignatureEncoding, Signer};
use rsa::PrivateKey as RsaKey;
use sha2_for_rsa::{Digest, Sha256};
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::time::Duration;
use x509_cert::builder::profile::BuilderProfile;
use x509_cert::builder::{Builder, CertificateBuilder};
use x509_cert::der::Encode;
use x509_cert::ext::Extension;
use x509_cert::name::Name;
use x509_cert::spki::{SubjectPublicKeyInfoOwned, SubjectPublicKeyInfoRef};
use x509_cert::TbsCertificate;
use zip::write::SimpleFileOptions;
use zip::{CompressionMethod, ZipArchive, ZipWriter};

// What Android's own tools use for the key they sign test builds with.
const PASSWORD: &str = "android";
const ALIAS: &str = "androiddebugkey";
const RSA_PKCS1_SHA256: u32 = 0x0103;
const V2_BLOCK: u32 = 0x7109_871a;
const CHUNK: usize = 1 << 20;

/// The key that signs apps made on this computer. Android only updates an app with one signed by the same key, so this
/// is the one that Android's own tools use, looked for in the same places and order. Without one, it is made in the
/// user's folder, where a newer builder finds it too.
pub fn key_file() -> Result<PathBuf> {
    let folder = |name: &str| std::env::var_os(name).filter(|v| !v.is_empty()).map(PathBuf::from);
    let home = folder(if cfg!(windows) { "USERPROFILE" } else { "HOME" }).context("There is no user folder")?;
    Ok(first_key(&[
        folder("ANDROID_USER_HOME"),
        folder("ANDROID_PREFS_ROOT").map(|f| f.join(".android")),
        folder("ANDROID_SDK_HOME").map(|f| f.join(".android")),
        Some(home.join(".android")),
    ]))
}

/// The first of these folders that has a key, or else the last.
pub fn first_key(folders: &[Option<PathBuf>]) -> PathBuf {
    let files: Vec<_> = folders.iter().flatten().map(|f| f.join("debug.keystore")).collect();
    files.iter().find(|f| f.is_file()).or(files.last()).cloned().unwrap_or_default()
}

pub struct Key {
    signer: SigningKey<Sha256>,
    public: Vec<u8>,
    certificate: Vec<u8>,
}

impl Key {
    /// Reads the key, or makes one if there is none yet. An unreadable one is never replaced.
    pub fn load_or_make(file: &Path) -> Result<Self> {
        if !file.exists() {
            write_atomic(file, &make_store()?)?;
        }
        Self::read(&fs::read(file)?).with_context(|| format!("The signing key {} cannot be used", file.display()))
    }

    fn read(store: &[u8]) -> Result<Self> {
        let store = KeyStore::from_pkcs12(store, PASSWORD, Pkcs12ImportPolicy::Relaxed)?;
        let (_, chain) = store.private_key_chain().context("It holds no private key")?;
        let key = RsaKey::from_pkcs8_der(chain.key().as_der())?;
        let certificate = chain.certs().first().context("It holds no certificate")?.as_der().to_vec();
        Ok(Self { public: key.to_public_key().to_public_key_der()?.as_bytes().to_vec(), signer: SigningKey::new(key), certificate })
    }
}

/// Only names itself: nothing but Android's comparison with the installed app looks at it.
struct SelfSigned(Name);
impl BuilderProfile for SelfSigned {
    fn get_issuer(&self, subject: &Name) -> Name {
        subject.clone()
    }
    fn get_subject(&self) -> Name {
        self.0.clone()
    }
    fn build_extensions(&self, _: SubjectPublicKeyInfoRef<'_>, _: SubjectPublicKeyInfoRef<'_>, _: &TbsCertificate)
        -> x509_cert::builder::Result<Vec<Extension>> {
        Ok(Vec::new())
    }
}

fn make_store() -> Result<Vec<u8>> {
    let key = RsaKey::new(&mut rand_core::UnwrapErr(getrandom::SysRng), 2048)?;
    let public = SubjectPublicKeyInfoOwned::from_key(&key.to_public_key())?;
    let years = Duration::from_secs(30 * 365 * 24 * 60 * 60);
    let builder = CertificateBuilder::new(SelfSigned("C=US,O=Android,CN=Android Debug".parse()?), 1u32.into(),
        x509_cert::time::Validity::from_now(years)?, public)?;
    let certificate = builder.build::<_, Signature>(&SigningKey::<Sha256>::new(key.clone()))?.to_der()?;
    let chain = PrivateKeyChain::new(&[1u8][..], PrivateKey::from_der(key.to_pkcs8_der()?.as_bytes())?, [Certificate::from_der(&certificate)?]);
    let mut store = KeyStore::new();
    store.add_entry(ALIAS, KeyStoreEntry::PrivateKeyChain(chain));
    Ok(store.writer(PASSWORD).write()?)
}

/// Copies `template` with `added` (names in the app, and their files) to `out` and signs that.
pub fn make(template: &Path, added: &[(&str, &Path)], out: &Path, key: &Key) -> Result<()> {
    fs::create_dir_all(out.parent().unwrap())?;
    let partial = out.with_extension("partial");
    let mut old = ZipArchive::new(File::open(template)?).context("The Quest app in the builder's files is damaged")?;
    let mut new = ZipWriter::new(File::options().read(true).write(true).create(true).truncate(true).open(&partial)?);
    // Android reads what is not compressed straight from the file: programs at whole pages, the rest at four bytes.
    let plain = |name: &str| SimpleFileOptions::default().compression_method(CompressionMethod::Stored)
        .with_alignment(if name.ends_with(".so") { 16384 } else { 4 });
    for i in 0..old.len() {
        let mut entry = old.by_index(i)?;
        let name = entry.name().to_owned();
        ensure!(added.iter().all(|a| a.0 != name), "The Quest app already has {name}");
        if entry.compression() == CompressionMethod::Stored {
            new.start_file(&name, plain(&name))?;
            std::io::copy(&mut entry, &mut new)?;
        } else {
            new.raw_copy_file(entry)?;
        }
    }
    for (name, file) in added {
        new.start_file(*name, plain(name))?;
        std::io::copy(&mut File::open(file).with_context(|| format!("{} is missing", file.display()))?, &mut new)?;
    }
    let mut file = new.finish()?;
    sign(&mut file, key)?;
    drop(file);
    crate::tools::rename(&partial, out)
}

fn prefixed(data: &[u8]) -> Vec<u8> {
    [&(data.len() as u32).to_le_bytes(), data].concat()
}

/// Android's digest: of the digests of every megabyte of the three parts.
fn digest(file: &mut File, directory: u64, end: u64, length: u64) -> Result<[u8; 32]> {
    let mut chunks = Vec::new();
    let mut buffer = vec![0; CHUNK];
    for (from, to) in [(0, directory), (directory, end), (end, length)] {
        file.seek(SeekFrom::Start(from))?;
        let mut left = to - from;
        while left > 0 {
            let part = &mut buffer[..left.min(CHUNK as u64) as usize];
            file.read_exact(part)?;
            chunks.push(Sha256::new().chain_update([0xa5]).chain_update((part.len() as u32).to_le_bytes()).chain_update(&*part).finalize());
            left -= part.len() as u64;
        }
    }
    let mut all = Sha256::new().chain_update([0x5a]).chain_update((chunks.len() as u32).to_le_bytes());
    for chunk in chunks {
        all.update(chunk);
    }
    Ok(all.finalize().into())
}

/// Signs a zip file without a comment, which is what `make` writes.
fn sign(file: &mut File, key: &Key) -> Result<()> {
    let length = file.seek(SeekFrom::End(0))?;
    let end = length - 22;
    let mut record = [0; 22];
    file.seek(SeekFrom::Start(end))?;
    file.read_exact(&mut record)?;
    ensure!(record.starts_with(b"PK\x05\x06"), "The app's zip file has an unexpected end");
    let directory = u32::from_le_bytes(record[16..20].try_into().unwrap()) as u64;
    // The place of the directory counts as if there were no signature.
    let digest = digest(file, directory, end, length)?;

    let algorithm = RSA_PKCS1_SHA256.to_le_bytes();
    let tagged = |data: &[u8]| prefixed(&prefixed(&[&algorithm[..], &prefixed(data)].concat()));
    let signed = [tagged(&digest), prefixed(&prefixed(&key.certificate)), prefixed(&[])].concat();
    let signature: Signature = key.signer.try_sign(&signed)?;
    let signer = [prefixed(&signed), tagged(&signature.to_vec()), prefixed(&key.public)].concat();
    let value = prefixed(&prefixed(&signer));

    let pair = [&(value.len() as u64 + 4).to_le_bytes()[..], &V2_BLOCK.to_le_bytes(), &value].concat();
    let size = (pair.len() as u64 + 24).to_le_bytes();
    let block = [&size[..], &pair, &size, b"APK Sig Block 42"].concat();

    file.seek(SeekFrom::Start(directory))?;
    let mut rest = Vec::new();
    file.read_to_end(&mut rest)?;
    let moved = (directory + block.len() as u64) as u32;
    let at = rest.len() - 6;
    rest[at..at + 4].copy_from_slice(&moved.to_le_bytes());
    file.seek(SeekFrom::Start(directory))?;
    file.write_all(&block)?;
    file.write_all(&rest)?;
    Ok(file.sync_all()?)
}
