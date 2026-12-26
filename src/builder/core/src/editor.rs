//! Fetches mii-creator at a pinned commit and builds its editor with ViiSports' bridge. mii-creator has no licence
//! file, so its code is not kept in this repository: it is downloaded and built on the user's PC.
use crate::process::{self, Cancel, Log};
use crate::{config::write_atomic, tools, Workspace};
use anyhow::{anyhow, ensure, Context, Result};
use sha2::{Digest, Sha256, Sha512};
use std::ffi::OsString;
use std::fs;
use std::io::Read;
use std::path::{Component, Path, PathBuf};

const REPOSITORY: &str = "https://github.com/AnonymousUser98/mii-creator";
const COMMIT: &str = "d0fded9b77858c4ae1eca3aad4f808c365e33055";
pub const RESOURCE_NAME: &str = "FFLResHigh.dat";

/// An npm package: name, version and the SHA-512 npm publishes for it. The packages are downloaded directly, so
/// neither Node.js nor npm is needed.
type Package = (&'static str, &'static str, &'static str);

/// esbuild's own program for this system.
#[cfg(windows)]
const ESBUILD: Package = ("@esbuild/win32-x64", "0.25.0", "6443681c9071036d02db317387a008e1f4fa46b68cce3630e312967a6453466455b4df5ce43707f6bfdfda284490c8ce5b978682bc02b251bff98ff76cbf831d");
#[cfg(all(target_os = "linux", target_arch = "x86_64"))]
const ESBUILD: Package = ("@esbuild/linux-x64", "0.25.0", "f7297dd6b1f0fdca70302372b540f1c23d978c5a7130bd32f4700e1fda4d5500e942b0711f2d350f1faf68cbb437508a6bf473043da1078bbffe77dcf927770b");
#[cfg(all(target_os = "linux", target_arch = "aarch64"))]
const ESBUILD: Package = ("@esbuild/linux-arm64", "0.25.0", "f500108d358d0ccfd59366e0065d7bc96b99c59350205d0e514b8f6512a80eda85da4e04b586e9ca21b9fc393b9ea78aea420958f62576439c06a8d78eb5259a");
#[cfg(all(target_os = "macos", target_arch = "x86_64"))]
const ESBUILD: Package = ("@esbuild/darwin-x64", "0.25.0", "0e00da62c3d61534b84b79d6a4570c9ffdf7659c0001e00528d1cd6b540dd2b238a548e0a9fd1fece3665dfe9ddb6b6a4d8f87f4535d81e6806be6081549f646");
#[cfg(all(target_os = "macos", target_arch = "aarch64"))]
const ESBUILD: Package = ("@esbuild/darwin-arm64", "0.25.0", "995c1d51be524643dac9569d20e23bf0aeda0273da9a87854766d3e67b3315467d3fc5292b8adab4e7586d9657612a8f28c1df4b5c1d1c2264d4fd4466945dbf");

/// What mii-creator's editor imports, directly or through another package.
const PACKAGES: [Package; 12] = [
    ("@datkat21/html", "1.2.0", "e864ab4d7f7ecbe8ae82c95965b4e06716761167c948aec382e31a4c5d1e2576993c7012c6f61195d86b534b3dea8d79b61afe592fd1d5ef50c025e40448c02f"),
    ("camera-controls", "2.10.1", "2a768a75cbe4049d48adbaf397c5c3e96b5996d9118e9f3af49c7c734ba3b3d2bef560fed43eebc81b02895a89614aadea2fc74791714fb44b01289e503f90e7"),
    ("charenc", "0.0.2", "cab2d0ff255415793383b10342c3e2784ff9dfed1195a593b3ec01aef5b7e9cca2949d9268359f978623eccb4b4d795e57db8429e7db00650fbf6fe2592a2844"),
    ("crypt", "0.0.2", "982c4196c1c5621f42f8756988469c7a6f051019cc5e053d832e3398d0be497019341ff589d829fdaba5149e058028bb18f1156dfca7834f761aa2f6936ae6a3"),
    ("gettext.js", "2.0.3", "d75832b6d6560540647a711580f32a2532fd4c829a1f83d6e9908c66bfa5357ae08981d7060f9b38601cf0e8df2c4f25be2d1d830b6aad27d271ddf5d0f94a27"),
    ("is-buffer", "1.1.6", "35c7402f0a579139b966fbdb93ba303944af56f04a0e028fe7f7b07d71339e64057ece194666a739e2814e34558e46b7405a0de9727ef45dd44aa7c7a93694e7"),
    ("jszip", "3.10.1", "c570ef79cc93a462eba85aef92b512a31c5f248e401fb53ccf1c6d55c969b14b4c0aae09436f742d8f005b973b1a09ebfd8fe82be6d031ba8adaa9ad937a4de2"),
    ("localforage", "1.10.0", "d78fc7d5a5fb8730419a687bb063ddf8038c92422b1ccdd9d4f0321a0662800d47d69e4ee403673325b3be90044ed1baf3f742e290b49dccb7f8f3c6cd76473e"),
    ("md5", "2.3.0", "4f51884d898568ab8ef75bf1ca840c1444ecb7e3bbd5550f114df37b918dcc39b439674ff2fd7389368010f52bff790bb18dd27ed833db8d80d527ad4220cbee"),
    ("postprocessing", "6.39.6", "1c85619d4f11f6d176601317385db1f932adde26be71a4871acc9c4aaadf91de36eaf1ff8f09bbc35f584025ac03c8cc4095ef02c9e22d832225a36e831505b4"),
    ("three", "0.173.0", "014c15995888114801c31249eecb671743643e9671c75699e968806d0fd0abad61e88f5447882b5ed64398ef269e568d3918479c80655c9d6e07120b10ab95cb"),
    ("vanilla-lazyload", "19.1.3", "6c130444fbb600525cdf992b4bef013a1abef9ce9d45f2faab7ebc9493e7912e54f767d141a81347716c36d6baf7f1ae91f6730f00c48c3e4cdd4ed5b928820f"),
];

/// UMD files that mii-creator imports as ES modules. Bun accepts that; esbuild needs them turned into one.
const UMD: [&str; 4] = ["struct-fu.js", "ffl-emscripten.js", "qrjs.min.js", "qr-scanner.umd.min.js"];
const WRAPPED: &str = "/* wrapped by ViiSports */";

pub fn site(ws: &Workspace) -> PathBuf {
    ws.at("build/mii-editor/site")
}

fn version(ws: &Workspace) -> Result<String> {
    let mut hash = Sha256::new();
    for file in ["bridge.ts", "index.html"] {
        hash.update(fs::read(ws.at("src/builder/editor").join(file))?);
    }
    Ok(format!("{COMMIT} {}", &format!("{:X}", hash.finalize())[..16]))
}

pub fn is_built(ws: &Workspace) -> bool {
    matches!((fs::read_to_string(site(ws).join("version.txt")), version(ws)), (Ok(built), Ok(now)) if built == now)
}

pub fn has_resource(ws: &Workspace) -> bool {
    site(ws).join(RESOURCE_NAME).is_file()
}

pub fn set_resource(ws: &Workspace, file: &Path) -> Result<()> {
    // "FFRA" is the magic of an FFL resource file.
    let mut magic = [0; 4];
    let read = fs::File::open(file)?.read_exact(&mut magic);
    ensure!(read.is_ok() && (&magic == b"FFRA" || &magic == b"ARFF"), "That is not an {RESOURCE_NAME} resource file.");
    fs::create_dir_all(site(ws))?;
    fs::copy(file, site(ws).join(RESOURCE_NAME))?;
    Ok(())
}

pub fn build(ws: &Workspace, log: Log, cancel: &Cancel) -> Result<()> {
    let home = ws.at("build/mii-editor");
    let source = home.join("source").join(format!("mii-creator-{COMMIT}"));
    if !source.join("package.json").is_file() {
        let zip = home.join("source.zip");
        log(&format!("Downloading {REPOSITORY} at {}...", &COMMIT[..7]));
        tools::download(&format!("{REPOSITORY}/archive/{COMMIT}.zip"), &zip, 0, log, cancel)?;
        log("Unpacking...");
        let into = home.join("source");
        if into.exists() {
            fs::remove_dir_all(&into)?;
        }
        // The resource file is Nintendo's; the user supplies their own.
        tools::unpack(&zip, "", &into, |name| name != RESOURCE_NAME, cancel)?;
        fs::remove_file(&zip)?;
    }
    install_packages(&home, &source.join("node_modules"), log, cancel)?;

    log("Bundling the editor...");
    fs::copy(ws.at("src/builder/editor/bridge.ts"), source.join("src/bridge.ts"))?;
    wrap_umd(&source.join("src"))?;
    let site = site(ws);
    fs::create_dir_all(site.join("dist"))?;
    copy_public(&source.join("public"), &site)?;
    let esbuild = source.join("node_modules").join(ESBUILD.0).join(if cfg!(windows) { "esbuild.exe" } else { "bin/esbuild" });
    #[cfg(unix)]
    fs::set_permissions(&esbuild, std::os::unix::fs::PermissionsExt::from_mode(0o755))?;
    let mut outdir = OsString::from("--outdir=");
    outdir.push(site.join("dist"));
    let mut args: Vec<OsString> = ["src/bridge.ts", "src/three.ts", "--bundle", "--format=esm", "--target=es2022", "--log-level=warning"]
        .map(OsString::from).into();
    args.push(outdir);
    let code = process::run(&esbuild, &args, &source, &[], log, cancel)?;
    ensure!(code == 0, "The editor build failed with exit code {code}.");
    let css = grass::from_path(source.join("src/scss/main.scss"), &grass::Options::default())
        .map_err(|e| anyhow!("The editor's styles could not be compiled: {e}"))?;
    fs::write(site.join("dist/main.css"), css)?;
    fs::copy(ws.at("src/builder/editor/index.html"), site.join("index.html"))?;
    fs::write(site.join("version.txt"), version(ws)?)?;
    log("The Mii editor is ready.");
    Ok(())
}

/// Downloads the packages, checks them and unpacks them where esbuild looks for them.
fn install_packages(home: &Path, modules: &Path, log: Log, cancel: &Cancel) -> Result<()> {
    let packages = || std::iter::once(&ESBUILD).chain(&PACKAGES);
    let wanted: String = packages().map(|(name, version, _)| format!("{name}@{version}\n")).collect();
    // Written last, so a half-done setup is repeated.
    let stamp = modules.join("viisports-packages.txt");
    if fs::read_to_string(&stamp).is_ok_and(|have| have == wanted) {
        return Ok(());
    }
    if modules.exists() {
        fs::remove_dir_all(modules)?;
    }
    for (name, version, sha512) in packages() {
        log(&format!("Downloading {name} {version}..."));
        let file = home.join("package.tgz");
        let base = name.rsplit('/').next().unwrap();
        tools::download(&format!("https://registry.npmjs.org/{name}/-/{base}-{version}.tgz"), &file, 0, log, cancel)?;
        let data = fs::read(&file)?;
        fs::remove_file(&file)?;
        ensure!(format!("{:x}", Sha512::digest(&data)) == *sha512, "The download of {name} is not the expected file.");
        unpack_package(&data, &modules.join(name), cancel).with_context(|| format!("{name} could not be unpacked"))?;
    }
    fs::write(stamp, wanted)?;
    Ok(())
}

/// Unpacks an npm package without its top folder.
pub fn unpack_package(tgz: &[u8], folder: &Path, cancel: &Cancel) -> Result<()> {
    for entry in tar::Archive::new(flate2::read::GzDecoder::new(tgz)).entries()? {
        cancel.check()?;
        let mut entry = entry?;
        if !entry.header().entry_type().is_file() {
            continue;
        }
        let path: PathBuf = entry.path()?.components().skip(1).collect();
        ensure!(path.components().all(|c| matches!(c, Component::Normal(_))), "unsafe path {}", path.display());
        let target = folder.join(path);
        fs::create_dir_all(target.parent().unwrap())?;
        std::io::copy(&mut entry, &mut fs::File::create(&target)?)?;
    }
    Ok(())
}

fn wrap_umd(folder: &Path) -> Result<()> {
    for entry in fs::read_dir(folder)? {
        let path = entry?.path();
        let name = path.file_name().unwrap().to_string_lossy().into_owned();
        if path.is_dir() {
            wrap_umd(&path)?;
        } else if UMD.contains(&name.as_str()) {
            let text = fs::read_to_string(&path)?;
            if !text.starts_with(WRAPPED) {
                // ffl.js imports struct-fu as a namespace and falls back to the global the UMD file would set.
                let global = if name == "struct-fu.js" { "\nglobalThis._ = module.exports;" } else { "" };
                write_atomic(&path, format!("{WRAPPED}\nconst module = {{ exports: {{}} }};\nconst exports = module.exports;\n\
                    {text}\nexport default module.exports;{global}").as_bytes())?;
            }
        }
    }
    Ok(())
}

/// Copies mii-creator's static files, but none of its own pages.
fn copy_public(from: &Path, to: &Path) -> Result<()> {
    fs::create_dir_all(to)?;
    for entry in fs::read_dir(from)? {
        let entry = entry?;
        let target = to.join(entry.file_name());
        if entry.path().is_dir() {
            copy_public(&entry.path(), &target)?;
        } else if ![RESOURCE_NAME, "index.html", "popup.html", "api-test.html"].iter().any(|n| entry.file_name() == *n) {
            fs::copy(entry.path(), target)?;
        }
    }
    Ok(())
}
