//! Looks on GitHub for a release that is newer than this builder, and puts it in the place of this one.
//!
//! Only the files of the release are replaced. The game, saves, Miis and backups are next to them and stay; what a build
//! added to the kit (the disc's files, translated code, tools) moves into the new kit. All moves are renames on one
//! drive, written down first, so that an update that fails or is cut off is undone.
use crate::process::{Cancel, Log};
use crate::{stage, tools, workspace, Workspace};
use anyhow::{ensure, Context, Result};
use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::time::Duration;

const NAME: &str = "ViiSportsBuilder";
const EXE: &str = "ViiSportsBuilder.exe";
/// Next to the builder, and only there during an update.
const FOLDER: &str = "update";
const MOVES: &str = "moves.json";
const DONE: &str = "done";

/// Where releases come from. Tests use a stand-in.
pub struct Source {
    /// Tells the newest published release. Drafts, pre-releases and dev builds are not in it.
    pub latest: String,
    pub releases: String,
}

impl Source {
    pub fn github() -> Self {
        Self {
            latest: "https://api.github.com/repos/meponderR/ViiSportsResort/releases/latest".into(),
            releases: "https://github.com/meponderR/ViiSportsResort/releases".into(),
        }
    }

    /// The newest release if it is newer than `current`, or None. Without any release it is None too.
    pub fn newer(&self, current: &str) -> Result<Option<Release>> {
        let response = tools::agent().get(&self.latest).config().http_status_as_error(false)
            .timeout_global(Some(Duration::from_secs(20))).build()
            .header("Accept", "application/vnd.github+json").call().context("GitHub could not be reached")?;
        if response.status() == 404 {
            return Ok(None);
        }
        ensure!(response.status() == 200, "GitHub answered {}", response.status());
        let mut text = String::new();
        response.into_body().into_reader().take(4 << 20).read_to_string(&mut text)?;
        let release: serde_json::Value = serde_json::from_str(&text)?;
        let tag = release["tag_name"].as_str().context("GitHub's answer has no version")?;
        let Some(version) = tag.strip_prefix('v').filter(|v| numbers(v).is_some() && numbers(v) > numbers(current)) else { return Ok(None) };
        let name = format!("{NAME}-{version}-win-x64.zip");
        let package = release["assets"].as_array().into_iter().flatten().find(|a| a["name"] == name.as_str()).and_then(|a| Some(Package {
            url: format!("{}/download/v{version}/{name}", self.releases),
            size: a["size"].as_u64()?,
            sha256: a["digest"].as_str()?.strip_prefix("sha256:")?.to_lowercase(),
        }));
        Ok(Some(Release { page: format!("{}/tag/v{version}", self.releases), version: version.into(), package }))
    }
}

#[derive(Clone, Debug)]
pub struct Release {
    pub version: String,
    pub page: String,
    /// The Windows package, if the release has one that can be checked.
    pub package: Option<Package>,
}

#[derive(Clone, Debug)]
pub struct Package {
    pub url: String,
    pub size: u64,
    pub sha256: String,
}

/// `1.2.3`. Anything else, such as `1.2.3-rc1`, is not a release's version.
fn numbers(version: &str) -> Option<[u32; 3]> {
    let parts: Vec<u32> = version.split('.')
        .map(|p| p.bytes().all(|b| b.is_ascii_digit()).then(|| p.parse().ok()).flatten()).collect::<Option<_>>()?;
    parts.try_into().ok()
}

/// The folder of a released builder that can replace itself. A clone is updated with git, and the packages for other
/// systems have never been tried.
pub fn home(ws: &Workspace) -> Option<PathBuf> {
    let home = ws.root.parent().filter(|h| ws.is_kit && ws.root.ends_with("kit") && h.join(EXE).is_file())?;
    cfg!(all(windows, target_arch = "x86_64")).then(|| home.to_owned())
}

/// Downloads, checks and puts in place. Returns the program to start instead of this one.
pub fn install(ws: &Workspace, release: &Release, log: Log, cancel: &Cancel) -> Result<PathBuf> {
    let home = home(ws).context("This builder cannot replace itself. Get the new one from GitHub.")?;
    let package = release.package.as_ref().context("This release has no package that can be checked. Get it from GitHub.")?;
    recover(&home)?;
    let folder = home.join(FOLDER);
    let result = (|| {
        fs::create_dir_all(&folder).with_context(|| format!("Nothing can be written to {}", home.display()))?;
        let zip = folder.join("new.zip");
        log("Downloading...");
        let hash = tools::download(&package.url, &zip, package.size, log, cancel)?;
        ensure!(hash == package.sha256, "The download is damaged. Try again.");
        log("Unpacking...");
        let new = folder.join("new");
        tools::unpack(&zip, NAME, &new, |_| true, cancel)?;
        let version = fs::read_to_string(new.join("kit").join(workspace::KIT_MARKER)).unwrap_or_default();
        ensure!(new.join(EXE).is_file() && workspace::is_root(&new.join("kit")) && version.trim() == release.version,
            "The package is not version {} of the builder.", release.version);
        log("Installing...");
        let translate = keep_times(ws, &new.join("kit"))?;
        // The new builder looks there for what it has to download again.
        tools::record_versions(ws)?;
        tools::stop_adb(ws);
        cancel.check()?;
        let moves = moves(&home, &new)?;
        fs::write(folder.join(MOVES), serde_json::to_string(&moves)?)?;
        for (from, to) in &moves {
            fs::create_dir_all(home.join(to).parent().unwrap())?;
            tools::rename(&home.join(from), &home.join(to))
                .context("Close every program and window that uses the builder's folder, then try again")?;
        }
        if translate {
            // Made by the old translator or project, so this step has to run again.
            let _ = fs::remove_file(ws.at("build/generated/build_shards/shards.cmake"));
        }
        fs::write(folder.join(DONE), "")?;
        Ok(home.join(EXE))
    })();
    if result.is_err() {
        recover(&home).context("The old version could not be put back. Start the builder again to try once more")?;
    }
    result
}

/// Undoes an update that did not finish. For the start of the builder, before it looks for its kit.
pub fn undo(home: &Path) -> Result<()> {
    let folder = home.join(FOLDER);
    // Without either file it is nothing but a download, or not ours.
    let moves = fs::read_to_string(folder.join(MOVES)).ok();
    if let Some(moves) = moves.filter(|_| !folder.join(DONE).is_file()) {
        for (from, to) in serde_json::from_str::<Vec<(String, String)>>(&moves)?.iter().rev() {
            let (from, to) = (home.join(from), home.join(to));
            if to.exists() && !from.exists() {
                tools::rename(&to, &from)?;
            }
        }
        fs::remove_file(folder.join(MOVES))?;
    }
    Ok(())
}

/// The same, and removes what a finished update left. That can take a moment, until the replaced program has closed.
pub fn recover(home: &Path) -> Result<()> {
    undo(home)?;
    let folder = home.join(FOLDER);
    for name in ["new", "new.partial", "old"] {
        remove(|| fs::remove_dir_all(folder.join(name)))?;
    }
    for name in ["new.zip", MOVES, DONE] {
        remove(|| fs::remove_file(folder.join(name)))?;
    }
    let _ = fs::remove_dir(&folder); // stays if something else is in it
    Ok(())
}

/// Tries for a while: the program that was replaced may still be closing.
fn remove(delete: impl Fn() -> std::io::Result<()>) -> Result<()> {
    for attempt in 0.. {
        match delete() {
            Err(e) if e.kind() != std::io::ErrorKind::NotFound && attempt < 25 => std::thread::sleep(Duration::from_millis(200)),
            Err(e) if e.kind() != std::io::ErrorKind::NotFound => return Err(e.into()),
            _ => break,
        }
    }
    Ok(())
}

fn names(folder: &Path) -> Result<Vec<String>> {
    let mut names = Vec::new();
    for entry in fs::read_dir(folder)? {
        names.push(entry?.file_name().into_string().ok().context("A file has a name that cannot be read")?);
    }
    names.sort();
    Ok(names)
}

/// Every move of the update, relative to the builder's folder.
fn moves(home: &Path, new: &Path) -> Result<Vec<(String, String)>> {
    let mut moves = Vec::new();
    let mut names_of_new = names(new)?;
    names_of_new.sort_by_key(|n| n == EXE); // last, so that until then there is a program to start
    for name in names_of_new {
        if home.join(&name).exists() {
            moves.push((name.clone(), format!("{FOLDER}/old/{name}")));
        }
        moves.push((format!("{FOLDER}/new/{name}"), name.clone()));
        if name == "kit" {
            // What the release does not have was put there by a build or the user.
            for inner in ["kit", "kit/tools"] {
                if !new.join(inner).is_dir() {
                    continue; // it moves as a whole
                }
                let there = names(&new.join(inner))?;
                for added in names(&home.join(inner)).unwrap_or_default().iter().filter(|n| !there.contains(n)) {
                    moves.push((format!("{FOLDER}/old/{inner}/{added}"), format!("{inner}/{added}")));
                }
            }
        }
    }
    Ok(moves)
}

/// Gives the files that did not change their old time, so that the next build only compiles what did. Returns whether
/// the game has to be translated again. The project file then looks new, which is what that step goes by.
fn keep_times(ws: &Workspace, new: &Path) -> Result<bool> {
    let same = |a: &Path, b: &Path| Ok::<_, anyhow::Error>(a.is_file() && a.metadata()?.len() == b.metadata()?.len() && fs::read(a)? == fs::read(b)?);
    let translate = translation_sources(&ws.root)? != translation_sources(new)?;
    for file in stage::files_in(new)? {
        let name = file.strip_prefix(new)?;
        let old = ws.root.join(name);
        let time = if name == Path::new(PROJECT) {
            // Its own changes count too, so it only keeps the old time if nothing at all changed.
            if translate { std::time::SystemTime::now() } else { old.metadata()?.modified()? }
        } else if same(&old, &file)? {
            old.metadata()?.modified()?
        } else {
            continue;
        };
        fs::File::options().write(true).open(&file)?.set_modified(time)?;
    }
    Ok(translate)
}

const PROJECT: &str = "projects/wsr/recomp.yml";

/// Everything that decides what the translator makes: its sources and the project. The program itself is another one
/// in every release, because its version is in it.
fn translation_sources(root: &Path) -> Result<Vec<(String, Vec<u8>)>> {
    let mut sources = Vec::new();
    for folder in ["projects", "src/translator"] {
        for file in stage::files_in(&root.join(folder)).unwrap_or_default() {
            let name = workspace::slashes(file.strip_prefix(root)?);
            if name.contains("/bin/") || name.contains("/obj/") {
                continue;
            }
            let mut data = fs::read(&file)?;
            if name.ends_with(".csproj") {
                data = String::from_utf8_lossy(&data).lines().filter(|l| !l.contains("<VersionPrefix>")).collect::<Vec<_>>().join("\n").into_bytes();
            }
            sources.push((name, data));
        }
    }
    sources.sort();
    Ok(sources)
}
