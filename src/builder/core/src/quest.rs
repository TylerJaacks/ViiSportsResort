//! Everything done on the headset, with adb: installing and starting the app, sending it the game's data, and copying
//! the save and Miis to and from it.
use crate::process::{self, find_on_path, Cancel, Log};
use crate::{mii_db, tools, us_text, workspace, Workspace};
use anyhow::{bail, ensure, Context, Result};
use std::cell::RefCell;
use std::ffi::OsString;
use std::fs::{self, File};
use std::path::{Path, PathBuf};
use std::time::Duration;

const PACKAGE: &str = "org.viisports.quest";

fn game_folder() -> String {
    format!("/sdcard/Android/data/{PACKAGE}/files/ViiSportsResort")
}

/// Where adb puts a file before it goes to its place. Pushing straight into the game's folder can fail with "remote
/// fchown failed", because adb then wants to set the owner of a file on the shared storage.
const LANDING: &str = "/data/local/tmp/viisports-transfer";

fn nand() -> String {
    game_folder() + "/NAND"
}

pub fn android_sdk() -> PathBuf {
    if let Some(home) = std::env::var_os("ANDROID_HOME") {
        return home.into();
    }
    let folder = |name: &str| PathBuf::from(std::env::var_os(name).unwrap_or_default());
    if cfg!(windows) {
        folder("LOCALAPPDATA").join("Android").join("Sdk")
    } else if cfg!(target_os = "macos") {
        folder("HOME").join("Library/Android/sdk")
    } else {
        folder("HOME").join("Android/Sdk")
    }
}

/// The adb to use. One that is already on the computer comes first: two versions keep ending each other's server.
pub fn adb(ws: &Workspace) -> Option<PathBuf> {
    let sdk = android_sdk().join("platform-tools").join(format!("adb{}", std::env::consts::EXE_SUFFIX));
    [sdk, ws.at(tools::ADB)].into_iter().find(|p| p.is_file()).or_else(|| find_on_path("adb"))
}

/// The local working copy of the headset's database.
pub fn local_copy(ws: &Workspace) -> PathBuf {
    ws.at("build/builder/quest/RFL_DB.dat")
}

/// The headset to talk to, from the output of `adb devices`. A cable comes before Wi-Fi, whose names have a port.
pub fn pick_device(devices: &str) -> Result<String> {
    let list: Vec<(&str, &str)> = devices.lines().filter_map(|l| l.split_once('\t')).map(|(s, state)| (s, state.trim())).collect();
    if list.iter().any(|d| d.1 == "unauthorized") && !list.iter().any(|d| d.1 == "device") {
        bail!("Put the headset on and allow USB debugging from this computer.");
    }
    list.iter().filter(|d| d.1 == "device").min_by_key(|d| d.0.contains(':')).map(|d| d.0.to_owned())
        .context("No headset found. Connect it with a USB cable and turn on USB debugging.")
}

fn adb_run(adb: &Path, args: &[OsString], cancel: &Cancel) -> Result<(i32, String)> {
    let lines = RefCell::new(Vec::new());
    let code = process::run(adb, args, &std::env::temp_dir(), &[], &|l| lines.borrow_mut().push(l.to_owned()), cancel)?;
    Ok((code, lines.into_inner().join("\n").trim().to_owned()))
}

/// What to tell the user when `adb install` fails.
pub fn install_problem(output: &str) -> String {
    if output.contains("INSTALL_FAILED_UPDATE_INCOMPATIBLE") {
        "The ViiSports on the headset was made on another computer or user account, so it cannot be updated from here. \
            Back up its save on the Saves page, uninstall it in the headset, then run this step again. Uninstalling \
            deletes the save on the headset.".into()
    } else if output.contains("INSUFFICIENT_STORAGE") {
        "The headset has too little free space.".into()
    } else {
        format!("The app could not be installed: {output}")
    }
}

pub struct Headset {
    adb: PathBuf,
    serial: OsString,
}

impl Headset {
    pub fn connect(ws: &Workspace) -> Result<Self> {
        let adb = adb(ws).context("adb is missing. The first step of a Quest build downloads it.")?;
        let serial = match std::env::var_os("ANDROID_SERIAL").filter(|s| !s.is_empty()) {
            Some(serial) => serial,
            None => pick_device(&adb_run(&adb, &["devices".into()], &Cancel::default())?.1)?.into(),
        };
        Ok(Self { adb, serial })
    }

    fn run(&self, args: &[OsString]) -> Result<(i32, String)> {
        self.run_until(args, &Cancel::default())
    }

    fn run_until(&self, args: &[OsString], cancel: &Cancel) -> Result<(i32, String)> {
        adb_run(&self.adb, &[&["-s".into(), self.serial.clone()], args].concat(), cancel)
    }

    /// For commands that must work.
    fn shell_ok(&self, line: &str, cancel: &Cancel) -> Result<String> {
        let (code, output) = self.run_until(&["shell".into(), line.into()], cancel)?;
        ensure!(code == 0, "adb: {output}");
        Ok(output)
    }

    fn shell(&self, line: &str) -> Result<(i32, String)> {
        self.run(&["shell".into(), line.into()])
    }

    /// Sends a file to LANDING, runs a command line that puts it in its place, and removes it from there again.
    fn deliver(&self, from: &Path, place: &str, cancel: &Cancel) -> Result<String> {
        let result = (|| {
            let (code, output) = self.run_until(&["push".into(), from.into(), LANDING.into()], cancel)?;
            ensure!(code == 0, "adb push failed: {output}");
            self.shell_ok(place, cancel)
        })();
        let _ = self.shell(&format!("rm -f {LANDING}"));
        result
    }

    /// "Quest 3", for example.
    pub fn model(&self) -> Result<String> {
        self.shell_ok("getprop ro.product.model", &Cancel::default())
    }

    pub fn install(&self, app: &Path, log: Log, cancel: &Cancel) -> Result<()> {
        ensure!(app.is_file(), "Build the Quest app first: {} does not exist.", app.display());
        self.require_stopped_game()?;
        log(&format!("Installing on the {}...", self.model()?));
        let (code, output) = self.run_until(&["install".into(), "-r".into(), "-g".into(), app.into()], cancel)?;
        ensure!(code == 0 && output.contains("Success"), "{}", install_problem(&output));
        Ok(())
    }

    pub fn launch(&self) -> Result<()> {
        self.require_stopped_game()?;
        let output = self.shell_ok(&format!("am start -n {PACKAGE}/.QuestActivity"), &Cancel::default())?;
        ensure!(!output.contains("Error"), "ViiSports could not be started: {output}");
        Ok(())
    }

    /// Sends the extracted disc, the settings and, if the headset has none yet, the save and Miis of this computer.
    pub fn send_data(&self, ws: &Workspace, log: Log, cancel: &Cancel) -> Result<()> {
        self.require_stopped_game()?;
        let folder = game_folder();
        if self.shell(&format!("test -d {folder} && echo yes"))?.1 != "yes" {
            // The app must make its folder itself: it may not write in one that adb makes.
            ensure!(self.shell(&format!("pm path {PACKAGE}"))?.1.contains("package:"), "Install ViiSports on the headset first.");
            log("Starting the app once, so that it makes its folder...");
            self.launch()?;
            for _ in 0..60 {
                cancel.check()?;
                std::thread::sleep(Duration::from_millis(250));
                if self.shell(&format!("test -d {folder} && echo yes"))?.1 == "yes" {
                    break;
                }
            }
            self.shell_ok(&format!("am force-stop {PACKAGE}"), cancel)?;
            self.shell_ok(&format!("test -d {folder}"), cancel).context("The app did not make its folder. Start it once in the headset, close it and try again")?;
        }

        let disc = ws.extracted();
        let there = self.shell(&format!("cd {folder}/DATA && find . -type f -exec stat -c '%s %n' {{}} +"))?.1;
        match missing_data(&listing(&disc)?, &there) {
            Missing::Nothing => log("The game data is already on the headset."),
            Missing::UsText => {
                log("Copying the American text to the headset...");
                self.send_folder(ws, &disc.join(US_TEXT), &format!("DATA/{US_TEXT}"), "", cancel)?;
            }
            Missing::All => {
                log("Copying the game data to the headset (about 850 MB)...");
                self.send_folder(ws, &disc, "DATA", "", cancel)?;
            }
        }
        let nand = ws.nand()?;
        if self.has_game()? {
            log("The headset keeps its own save. The Saves page can replace it.");
        } else if nand.is_dir() {
            log("Copying the save and Miis of this computer...");
            // The game writes there, and what adb makes belongs to another user.
            self.send_folder(ws, &nand, "NAND", "chmod -R a+rwX NAND.new && ", cancel)?;
        }
        // The old Config.toml may belong to another user, so it is replaced and not written to.
        // The settings changed in the game stay, until a new version of the builder brings other ones.
        let config = ws.at("tools/quest_config.toml");
        let hash = sha256(&fs::read(&config)?);
        if !self.shell(&format!("sha256sum {folder}/Config.default.toml"))?.1.starts_with(&hash) {
            self.deliver(&config, &format!("cat {LANDING} > {folder}/Config.default.toml"), cancel)?;
            log("New settings. The old ones stay on the headset as Config.old.toml.");
            self.shell_ok(&format!("cd {folder} && (test ! -f Config.toml || cp Config.toml Config.old.toml) && \
                cp Config.default.toml Config.new.toml && chmod 666 Config.new.toml && mv -f Config.new.toml Config.toml"), cancel)?;
        }
        Ok(())
    }

    /// Replaces a folder of the game. It goes as one tar file, because sending folders fails on the Quest 3, and only
    /// takes the place of the old one when all of it is there.
    fn send_folder(&self, ws: &Workspace, from: &Path, name: &str, finish: &str, cancel: &Cancel) -> Result<()> {
        let local = ws.at("build/builder/quest").join(format!("{}.tar", name.replace('/', "-")));
        fs::create_dir_all(local.parent().unwrap())?;
        let folder = game_folder();
        let result = (|| {
            let mut out = tar::Builder::new(std::io::BufWriter::new(File::create(&local)?));
            out.mode(tar::HeaderMode::Deterministic);
            for file in crate::stage::files_in(from)? {
                cancel.check()?;
                out.append_path_with_name(&file, workspace::slashes(file.strip_prefix(from)?))?;
            }
            out.into_inner()?.into_inner().map_err(|e| e.into_error())?;
            self.deliver(&local, &format!("cd {folder} && rm -rf {name}.new && mkdir {name}.new && tar -xf {LANDING} -C {name}.new && \
                {finish}rm -rf {name} && mv {name}.new {name}"), cancel)
        })();
        let _ = fs::remove_file(&local);
        let _ = self.shell(&format!("rm -rf {folder}/{name}.tar {folder}/{name}.new"));
        result.map(|_| ())
    }

    pub fn game_running(&self) -> Result<bool> {
        let (code, output) = self.shell(&format!("pidof {PACKAGE}"))?;
        ensure!(code == 0 || output.is_empty(), "adb: {output}");
        Ok(!output.is_empty())
    }

    pub fn require_stopped_game(&self) -> Result<()> {
        ensure!(!self.game_running()?, "Close ViiSports on the headset first.");
        Ok(())
    }

    /// Whether the game's data is on the headset.
    pub fn has_game(&self) -> Result<bool> {
        Ok(self.shell(&format!("test -d {} && echo yes", nand()))?.1 == "yes")
    }

    /// When the file on the NAND was last written, in seconds, or None if there is none.
    pub fn modified(&self, file: &str) -> Result<Option<i64>> {
        let path = format!("{}/{file}", nand());
        let (code, output) = self.shell(&format!("test ! -e {path} || stat -c %Y {path}"))?;
        ensure!(code == 0, "adb: {output}");
        if output.is_empty() { Ok(None) } else { Ok(Some(output.parse().with_context(|| format!("adb: {output}"))?)) }
    }

    /// Copies a file of the NAND here. False if the headset has none.
    pub fn pull(&self, file: &str, to: &Path) -> Result<bool> {
        let path = format!("{}/{file}", nand());
        let (_, state) = self.shell(&format!("if [ ! -e {path} ]; then echo none; elif [ -r {path} ]; then echo yes; else echo closed; fi"))?;
        match state.as_str() {
            "none" => return Ok(false),
            "yes" => {}
            // Versions before the Saves page made files that only the game itself could read.
            "closed" => bail!("The ViiSports on your headset is too old for this. Install the current version on it (Build page, Quest), \
                start it once, close it and try again."),
            other => bail!("adb: {other}"),
        }
        let (code, output) = self.run(&["pull".into(), path.into(), to.into()])?;
        ensure!(code == 0, "adb pull failed: {output}");
        Ok(true)
    }

    /// Replaces files of the NAND. Nothing changes there before all of them have arrived whole.
    pub fn push(&self, files: &[(&str, &Path)]) -> Result<()> {
        let mut swap = Vec::new();
        for (file, from) in files {
            let path = format!("{}/{file}", nand());
            let new = format!("{path}.new");
            let folder = path.rsplit_once('/').unwrap().0;
            // The game must be able to write in folders and files that adb makes.
            let (code, output) = self.shell(&format!("test -d {folder} || (umask 0; mkdir -p {folder})"))?;
            ensure!(code == 0, "adb: {output}");
            self.deliver(from, &format!("cat {LANDING} > {new}"), &Cancel::default())?;
            let (_, sum) = self.shell(&format!("chmod 666 {new}; sha256sum < {new}"))?;
            ensure!(sum.split_whitespace().next() == Some(sha256(&fs::read(from)?).as_str()),
                "The copy on the headset is damaged; nothing was changed there.");
            swap.push(format!("mv -f {new} {path}"));
        }
        self.require_stopped_game()?;
        let (code, output) = self.shell(&swap.join(" && "))?;
        ensure!(code == 0, "adb: {output}");
        Ok(())
    }
}

/// The size and name of every file, as the headset's `stat` prints them.
fn listing(folder: &Path) -> Result<String> {
    let mut lines = String::new();
    for file in crate::stage::files_in(folder)? {
        lines += &format!("{} ./{}\n", file.metadata()?.len(), workspace::slashes(file.strip_prefix(folder)?));
    }
    Ok(lines)
}

pub fn same_files(here: &str, there: &str) -> bool {
    let sorted = |text: &str| {
        let mut lines: Vec<_> = text.lines().map(|l| l.trim_end().to_owned()).collect();
        lines.sort();
        lines
    };
    sorted(here) == sorted(there)
}

/// The folder of us_text::OUT_FILE.
const US_TEXT: &str = "text_us";

#[derive(Debug, PartialEq)]
pub enum Missing {
    Nothing,
    UsText,
    All,
}

/// What to send of the disc's files, from two listings with the sizes. The American text can be added later, and is
/// small, so everything else does not go again for it.
pub fn missing_data(here: &str, there: &str) -> Missing {
    if same_files(here, there) {
        return Missing::Nothing;
    }
    let disc = |text: &str| text.lines().filter(|l| !l.contains(&format!(" ./{US_TEXT}/"))).collect::<Vec<_>>().join("\n");
    let has_text = here.lines().any(|l| l.ends_with(us_text::OUT_FILE));
    if has_text && same_files(&disc(here), &disc(there)) { Missing::UsText } else { Missing::All }
}

fn sha256(data: &[u8]) -> String {
    use sha2::Digest;
    sha2::Sha256::digest(data).iter().map(|b| format!("{b:02x}")).collect()
}

/// Fetches the headset's Mii database, if it has one.
pub fn pull(ws: &Workspace) -> Result<()> {
    let headset = Headset::connect(ws)?;
    headset.require_stopped_game()?;
    let local = local_copy(ws);
    fs::create_dir_all(local.parent().unwrap())?;
    if local.exists() {
        fs::remove_file(&local)?;
    }
    headset.pull(mii_db::NAND_PATH, &local)?;
    Ok(())
}

pub fn push(ws: &Workspace) -> Result<()> {
    let headset = Headset::connect(ws)?;
    headset.require_stopped_game()?;
    headset.push(&[(mii_db::NAND_PATH, &local_copy(ws))])
}
