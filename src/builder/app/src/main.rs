// Starting the released builder opens no console window.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod editor_page;

use serde::Serialize;
use std::collections::BTreeMap;
use std::fs;
use std::io::{BufWriter, Write};
use std::path::PathBuf;
use std::process::Child;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tauri::ipc::Invoke;
use tauri::{AppHandle, Emitter, Manager, State, WindowEvent};
use tauri_plugin_opener::OpenerExt;
use viisports_core::config::GameConfig;
use viisports_core::mii::MiiFields;
use viisports_core::miis::{self, MiiList, Miis};
use viisports_core::pipeline::{self, BuildOptions, Pipeline, Requirement, Step};
use viisports_core::process::{Cancel, Cancelled};
use viisports_core::saves::{Backup, Saves, Side};
use viisports_core::updates::{self, Release, Source};
use viisports_core::{editor, launcher, process, quest, settings, workspace, Workspace};

#[derive(Default)]
struct App {
    workspace: Mutex<Option<Workspace>>,
    /// The build or editor setup that is running. There is one at a time.
    job: Mutex<Option<Cancel>>,
    game: Mutex<Option<Child>>,
    last_exit: Mutex<Option<String>>,
    /// The newer release that was found.
    release: Mutex<Option<Release>>,
}

/// Errors reach the page as text, with their causes.
struct Error(anyhow::Error);
impl<E: Into<anyhow::Error>> From<E> for Error {
    fn from(error: E) -> Self {
        Self(error.into())
    }
}
impl Serialize for Error {
    fn serialize<S: serde::Serializer>(&self, to: S) -> Result<S::Ok, S::Error> {
        to.serialize_str(&format!("{:#}", self.0))
    }
}
type Result<T, E = Error> = std::result::Result<T, E>;

impl App {
    fn ws(&self) -> Result<Workspace> {
        self.workspace.lock().unwrap().clone().ok_or_else(|| anyhow::anyhow!("The builder's kit folder was not found.").into())
    }
    fn busy(&self) -> bool {
        self.job.lock().unwrap().is_some()
    }
}

// ---- general ---------------------------------------------------------------

/// What an update starts the new version with.
const UPDATED: &str = "--updated";

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct Start {
    version: &'static str,
    root: Option<String>,
    is_kit: bool,
    os: &'static str,
    quest_available: bool,
    can_start_games: bool,
    default_jobs: usize,
    default_disc: String,
    default_us_disc: String,
    built: bool,
    /// This is the first start after an update.
    updated: bool,
}

#[tauri::command(async)]
fn start(app: State<App>) -> Start {
    let ws = app.workspace.lock().unwrap().clone();
    let ws = ws.as_ref();
    let found = |disc: fn(&Workspace) -> PathBuf| ws.map(disc).filter(|d| d.is_file()).map_or(String::new(), |d| d.display().to_string());
    Start {
        version: env!("CARGO_PKG_VERSION"),
        root: ws.map(|w| w.root.display().to_string()),
        is_kit: ws.is_some_and(|w| w.is_kit),
        os: std::env::consts::OS,
        quest_available: ws.is_some_and(Pipeline::quest_available),
        can_start_games: launcher::can_start_games(),
        default_jobs: pipeline::default_jobs(),
        default_disc: found(Workspace::default_disc),
        default_us_disc: found(Workspace::default_us_disc),
        built: ws.is_some_and(launcher::is_built),
        updated: std::env::args().any(|a| a == UPDATED),
    }
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct NewRelease {
    version: String,
    /// Otherwise the page only links to it.
    can_install: bool,
}

/// The release that is newer than this builder, if there is one.
#[tauri::command(async)]
fn new_release(app: State<App>) -> Result<Option<NewRelease>> {
    #[allow(unused_mut)]
    let mut source = Source::github();
    #[cfg(debug_assertions)] // to try an update without a real release
    if let Ok(url) = std::env::var("VIISPORTS_TEST_RELEASES") {
        source = Source { latest: format!("{url}/latest"), releases: format!("{url}/releases") };
    }
    let release = source.newer(env!("CARGO_PKG_VERSION"))?;
    let can_replace = app.ws().is_ok_and(|ws| updates::home(&ws).is_some());
    let found = release.as_ref().map(|r| NewRelease { version: r.version.clone(), can_install: can_replace && r.package.is_some() });
    *app.release.lock().unwrap() = release;
    Ok(found)
}

fn found_release(app: &App) -> Result<Release> {
    app.release.lock().unwrap().clone().ok_or_else(|| anyhow::anyhow!("No newer version was found.").into())
}

/// Opens the release's page in the browser.
#[tauri::command(async)]
fn open_release(handle: AppHandle, app: State<App>) -> Result<()> {
    Ok(handle.opener().open_url(found_release(&app)?.page, None::<&str>)?)
}

/// Installs the newer release and starts it instead of this one.
#[tauri::command(async)]
fn update(handle: AppHandle, app: State<App>) -> Result<()> {
    if process::game_running() {
        return Err(anyhow::anyhow!("Close ViiSports first.").into());
    }
    let (ws, release) = (app.ws()?, found_release(&app)?);
    // Not in the kit's logs: an open file would keep the kit from being moved.
    run_job(handle.clone(), "update", std::env::temp_dir().join("viisports-builder-update.log"), move |log, _, cancel| {
        let program = updates::install(&ws, &release, log, cancel)?;
        process::command(&program).arg(UPDATED).current_dir(program.parent().unwrap()).spawn()
            .map_err(|e| anyhow::anyhow!("The new version is installed but could not be started ({e}). Start the builder again."))?;
        handle.exit(0);
        Ok(())
    })
}

#[tauri::command(async)]
fn choose_workspace(app: State<App>, folder: PathBuf) -> Result<()> {
    // The kit itself, or the folder it is in.
    let folder = [folder.join("kit"), folder].into_iter().find(|f| workspace::is_root(f))
        .ok_or_else(|| anyhow::anyhow!("That folder has no projects/wsr/recomp.yml."))?;
    *app.workspace.lock().unwrap() = Some(Workspace::new(folder)?);
    Ok(())
}

/// Opens one of the builder's own places in the system's file manager or text editor.
#[tauri::command(async)]
fn open(handle: AppHandle, app: State<App>, what: &str) -> Result<()> {
    let ws = app.ws()?;
    let path = match what {
        "game" => ws.game_out(),
        "backups" => ws.mii_backups(),
        "save-backups" => ws.save_backups(),
        "build-log" => ws.logs().join("builder.log"),
        "game-log" => launcher::newest_log(&ws).ok_or_else(|| anyhow::anyhow!("There is no log yet."))?,
        _ => return Err(anyhow::anyhow!("Unknown place {what}").into()),
    };
    if !path.exists() && what != "build-log" {
        fs::create_dir_all(&path)?;
    }
    Ok(handle.opener().open_path(path.to_string_lossy(), None::<&str>)?)
}

#[tauri::command]
fn quit(handle: AppHandle, app: State<App>) {
    if let Some(job) = app.job.lock().unwrap().as_ref() {
        job.cancel();
    }
    std::thread::spawn(move || {
        // Give the build a moment to end the programs it started.
        for _ in 0..100 {
            if !handle.state::<App>().busy() { break }
            std::thread::sleep(Duration::from_millis(50));
        }
        handle.exit(0);
    });
}

// ---- play ------------------------------------------------------------------

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct PlayStatus {
    built: bool,
    running: bool,
    building: bool,
    problem: Option<String>,
    /// The only thing missing is a Mii of the player's own.
    needs_mii: bool,
    /// The version the game was built from, if that is not this one.
    other_version: Option<String>,
    last_exit: Option<String>,
    has_log: bool,
    /// Every setting the page shows, or none before the game has made its settings file.
    settings: Option<BTreeMap<&'static str, String>>,
    folder: String,
    usual_folder: bool,
}

#[tauri::command(async)]
fn play_status(app: State<App>) -> Result<PlayStatus> {
    let ws = app.ws()?;
    let mut game = app.game.lock().unwrap();
    if let Some(status) = game.as_mut().and_then(|g| g.try_wait().ok().flatten()) {
        *app.last_exit.lock().unwrap() = (!status.success())
            .then(|| format!("The game closed with an error ({status}). The newest log may say why."));
        *game = None;
    }
    let running = game.is_some() || process::game_running();
    let config = GameConfig::new(ws.config_path());
    Ok(PlayStatus {
        built: launcher::is_built(&ws),
        running,
        building: app.busy(),
        problem: launcher::problem(&ws),
        needs_mii: launcher::setup_problem(&ws).is_none() && launcher::needs_mii(&ws),
        other_version: launcher::other_version(&ws),
        last_exit: app.last_exit.lock().unwrap().clone(),
        has_log: launcher::newest_log(&ws).is_some(),
        settings: config.exists().then(|| settings::read(&config)),
        folder: ws.game_out().display().to_string(),
        usual_folder: ws.game_out() == ws.usual_game_out(),
    })
}

#[tauri::command(async)]
fn play(app: State<App>) -> Result<()> {
    let ws = app.ws()?;
    let mut game = app.game.lock().unwrap();
    if game.is_some() || process::game_running() {
        return Err(anyhow::anyhow!("ViiSports is already running.").into());
    }
    if let Some(problem) = launcher::problem(&ws) {
        return Err(anyhow::anyhow!(problem).into());
    }
    *app.last_exit.lock().unwrap() = None;
    *game = Some(launcher::start(&ws)?);
    Ok(())
}

#[tauri::command(async)]
fn set_option(app: State<App>, option: &str, value: &str) -> Result<()> {
    // The game writes the same file, so it is only changed while the game is closed.
    if process::game_running() {
        return Err(anyhow::anyhow!("Close ViiSports first.").into());
    }
    Ok(settings::set(&GameConfig::new(app.ws()?.config_path()), option, value)?)
}

/// Uses the game in another folder, or the usual one without a folder.
#[tauri::command(async)]
fn set_game_folder(app: State<App>, folder: Option<PathBuf>) -> Result<()> {
    // Held until the end, so that no build starts in between.
    let job = app.job.lock().unwrap();
    if job.is_some() {
        return Err(anyhow::anyhow!("Wait until the builder is done.").into());
    }
    if process::game_running() {
        return Err(anyhow::anyhow!("Close ViiSports first.").into());
    }
    let mut ws = app.ws()?;
    ws.set_game_folder(folder.as_deref())?;
    *app.workspace.lock().unwrap() = Some(ws);
    *app.last_exit.lock().unwrap() = None;
    Ok(())
}

// ---- build -----------------------------------------------------------------

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct Plan {
    version: &'static str,
    /// See Pipeline::other_version.
    other_version: Option<String>,
    requirements: Vec<Requirement>,
    steps: Vec<Step>,
}

#[tauri::command(async)]
fn build_plan(app: State<App>, options: BuildOptions) -> Result<Plan> {
    let ws = app.ws()?;
    let pipeline = Pipeline { ws: &ws, options: &options };
    Ok(Plan { version: env!("CARGO_PKG_VERSION"), other_version: pipeline.other_version(), requirements: pipeline.requirements(), steps: pipeline.steps() })
}

#[tauri::command(async)]
fn add_fonts(app: State<App>, files: Vec<PathBuf>) -> Result<()> {
    Ok(pipeline::install_fonts(&app.ws()?, &files)?)
}

#[derive(Clone, Serialize)]
#[serde(rename_all = "camelCase", tag = "type")]
enum JobEvent {
    Step { id: String },
    Log { lines: Vec<String> },
    Done { error: Option<String>, cancelled: bool },
}

/// Runs work in the background. Its lines go to a log file and, a few times a second, to the page as events.
fn run_job(handle: AppHandle, event: &'static str, log_file: PathBuf,
    work: impl FnOnce(&dyn Fn(&str), &dyn Fn(JobEvent), &Cancel) -> anyhow::Result<()> + Send + 'static) -> Result<()> {
    let app = handle.state::<App>();
    let cancel = Cancel::default();
    {
        let mut job = app.job.lock().unwrap();
        if job.is_some() {
            return Err(anyhow::anyhow!("Something else is still running.").into());
        }
        fs::create_dir_all(log_file.parent().unwrap())?;
        *job = Some(cancel.clone());
    }
    let handle = handle.clone();
    std::thread::spawn(move || {
        let pending = Arc::new(Mutex::new(Vec::<String>::new()));
        let finished = Arc::new(AtomicBool::new(false));
        let flush = |handle: &AppHandle, pending: &Mutex<Vec<String>>| {
            let lines = std::mem::take(&mut *pending.lock().unwrap());
            if !lines.is_empty() {
                let _ = handle.emit(event, JobEvent::Log { lines });
            }
        };
        let flusher = std::thread::spawn({
            let (handle, pending, finished) = (handle.clone(), pending.clone(), finished.clone());
            move || while !finished.load(Ordering::SeqCst) {
                flush(&handle, &pending);
                std::thread::sleep(Duration::from_millis(120));
            }
        });
        let file = Mutex::new(fs::File::create(log_file).map(BufWriter::new).ok());
        let log = |line: &str| {
            if let Some(file) = file.lock().unwrap().as_mut() {
                let _ = writeln!(file, "{line}").and_then(|_| file.flush());
            }
            pending.lock().unwrap().push(line.to_owned());
        };
        let emit = |e: JobEvent| {
            flush(&handle, &pending); // so the lines before it arrive first
            let _ = handle.emit(event, e);
        };
        // A panic must not leave the builder busy for ever.
        let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| work(&log, &emit, &cancel)))
            .unwrap_or_else(|_| Err(anyhow::anyhow!("The builder has a bug: this step stopped unexpectedly.")));
        let cancelled = result.as_ref().is_err_and(|e| e.is::<Cancelled>());
        let error = result.err().filter(|_| !cancelled).map(|e| format!("{e:#}"));
        if let Some(error) = &error {
            log(&format!("ERROR: {error}"));
        }
        finished.store(true, Ordering::SeqCst);
        let _ = flusher.join();
        *handle.state::<App>().job.lock().unwrap() = None;
        emit(JobEvent::Done { error, cancelled });
    });
    Ok(())
}

#[tauri::command(async)]
fn build_start(handle: AppHandle, app: State<App>, options: BuildOptions, steps: Vec<String>) -> Result<()> {
    let ws = app.ws()?;
    run_job(handle, "build", ws.logs().join("builder.log"), move |log, emit, cancel| {
        let pipeline = Pipeline { ws: &ws, options: &options };
        for step in pipeline.steps().iter().filter(|s| steps.iter().any(|id| id == s.id)) {
            cancel.check()?;
            emit(JobEvent::Step { id: step.id.into() });
            log(&format!("== {}", step.title));
            pipeline.run(step.id, log, cancel)?;
        }
        Ok(())
    })
}

#[tauri::command]
fn job_cancel(app: State<App>) {
    if let Some(job) = app.job.lock().unwrap().as_ref() {
        job.cancel();
    }
}

// ---- Miis ------------------------------------------------------------------

#[tauri::command(async)]
fn mii_list(app: State<App>, quest: bool) -> Result<MiiList> {
    Ok(Miis { ws: &app.ws()?, quest }.list()?)
}

#[tauri::command(async)]
fn mii_check(fields: MiiFields) -> Vec<String> {
    miis::check(&fields)
}

#[tauri::command(async)]
fn mii_save(app: State<App>, quest: bool, id: Option<String>, fields: MiiFields) -> Result<MiiList> {
    Ok(Miis { ws: &app.ws()?, quest }.save(id.as_deref(), &fields)?)
}

#[tauri::command(async)]
fn mii_quick(app: State<App>, quest: bool, name: &str, female: bool, color: i64) -> Result<MiiList> {
    Ok(Miis { ws: &app.ws()?, quest }.quick(name, female, color)?)
}

#[tauri::command(async)]
fn mii_delete(app: State<App>, quest: bool, id: String) -> Result<MiiList> {
    Ok(Miis { ws: &app.ws()?, quest }.delete(&id)?)
}

#[tauri::command(async)]
fn mii_import(app: State<App>, quest: bool, files: Vec<PathBuf>) -> Result<MiiList> {
    Ok(Miis { ws: &app.ws()?, quest }.import(&files)?)
}

#[tauri::command(async)]
fn mii_export(app: State<App>, quest: bool, id: String, file: PathBuf) -> Result<()> {
    Ok(Miis { ws: &app.ws()?, quest }.export(&id, &file)?)
}

#[derive(Serialize)]
struct EditorStatus {
    built: bool,
    resource: bool,
    quest: bool,
}

#[tauri::command(async)]
fn editor_status(app: State<App>) -> Result<EditorStatus> {
    let ws = app.ws()?;
    Ok(EditorStatus {
        built: editor::is_built(&ws),
        resource: editor::has_resource(&ws),
        quest: quest::adb(&ws).is_some(),
    })
}

#[tauri::command(async)]
fn editor_resource(app: State<App>, file: PathBuf) -> Result<()> {
    Ok(editor::set_resource(&app.ws()?, &file)?)
}

#[tauri::command(async)]
fn editor_setup(handle: AppHandle, app: State<App>) -> Result<()> {
    let ws = app.ws()?;
    run_job(handle, "editor", ws.logs().join("mii-editor-setup.log"), move |log, _, cancel| editor::build(&ws, log, cancel))
}

#[tauri::command(async)]
fn editor_error(app: State<App>, message: String) -> Result<()> {
    let logs = app.ws()?.logs();
    fs::create_dir_all(&logs)?;
    let mut file = fs::File::options().create(true).append(true).open(logs.join("mii-editor.log"))?;
    Ok(writeln!(file, "{message}")?)
}

// ---- saves -----------------------------------------------------------------

/// The name of the connected headset, or an error that says what to do.
#[tauri::command(async)]
fn headset(app: State<App>) -> Result<String> {
    Ok(quest::Headset::connect(&app.ws()?)?.model()?)
}

#[tauri::command(async)]
fn save_side(app: State<App>, quest: bool) -> Result<Side> {
    Ok(Saves { ws: &app.ws()? }.side(quest)?)
}

#[tauri::command(async)]
fn save_backups(app: State<App>) -> Result<Vec<Backup>> {
    Ok(Saves { ws: &app.ws()? }.backups()?)
}

// These hold the game's lock, so that it is not started in between.
#[tauri::command(async)]
fn save_back_up(app: State<App>, quest: bool) -> Result<()> {
    let _game = app.game.lock().unwrap();
    Ok(Saves { ws: &app.ws()? }.back_up(quest)?)
}

#[tauri::command(async)]
fn save_restore(app: State<App>, name: &str, quest: bool) -> Result<()> {
    let _game = app.game.lock().unwrap();
    Ok(Saves { ws: &app.ws()? }.restore(name, quest)?)
}

#[tauri::command(async)]
fn save_transfer(app: State<App>, to_quest: bool) -> Result<()> {
    let _game = app.game.lock().unwrap();
    Ok(Saves { ws: &app.ws()? }.transfer(to_quest)?)
}

fn find_workspace() -> Option<Workspace> {
    // An update that was cut off is undone first, or there may be no kit to find.
    if let Some(home) = std::env::current_exe().ok().and_then(|e| Some(e.parent()?.to_owned())) {
        if let Err(error) = updates::undo(&home) {
            eprintln!("The update could not be undone: {error:#}");
        }
        std::thread::spawn(move || updates::recover(&home));
    }
    let beside = std::env::current_exe().ok().and_then(|e| Workspace::find(e.parent()?));
    beside.or_else(|| Workspace::find(&std::env::current_dir().ok()?))
}

fn main() {
    // Tauri panics on the main thread when the web view cannot start.
    let report = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        report(info);
        if std::thread::current().name() == Some("main") {
            failed(&info.to_string());
        }
    }));
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_opener::init())
        .manage(App { workspace: Mutex::new(find_workspace()), ..Default::default() })
        .register_uri_scheme_protocol("miieditor", |context, request| {
            editor_page::serve(context.app_handle().state::<App>().workspace.lock().unwrap().as_ref(), request.uri().path())
        })
        .invoke_handler(page_only(tauri::generate_handler![
            start, new_release, open_release, update, choose_workspace, open, quit, play_status, play, set_option, set_game_folder, build_plan, add_fonts, build_start, job_cancel,
            mii_list, mii_check, mii_save, mii_quick, mii_delete, mii_import, mii_export,
            editor_status, editor_resource, editor_setup, editor_error,
            save_side, headset, save_backups, save_back_up, save_restore, save_transfer
        ]))
        .on_window_event(|window, event| {
            if let WindowEvent::CloseRequested { api, .. } = event {
                if window.state::<App>().busy() {
                    api.prevent_close();
                    let _ = window.emit("close-requested", ());
                }
            }
        })
        .run(tauri::generate_context!())
        .unwrap_or_else(|e| failed(&e.to_string()));
}

/// Refuses commands from the Mii editor's frame, which runs code that is not ours. On Windows Tauri's own scripts
/// and key also reach frames, so the frame's content policy would otherwise be the only thing in the way.
fn page_only(handler: impl Fn(Invoke) -> bool + Send + Sync + 'static) -> impl Fn(Invoke) -> bool + Send + Sync + 'static {
    move |invoke| {
        // The browser sets this header; a page cannot change it.
        let origin = invoke.message.headers().get("Origin").and_then(|o| o.to_str().ok()).unwrap_or("");
        if origin.contains("miieditor") {
            invoke.resolver.reject("Not allowed from the Mii editor.");
            return true;
        }
        handler(invoke)
    }
}

/// Without this a released builder, which has no console, would fail to start without a word.
fn failed(error: &str) {
    let help = if cfg!(windows) {
        "If this keeps happening, restart the PC, or install the Microsoft Edge WebView2 runtime."
    } else {
        "It needs WebKitGTK 4.1 (libwebkit2gtk-4.1) on Linux."
    };
    rfd::MessageDialog::new().set_level(rfd::MessageLevel::Error).set_title("ViiSports Builder")
        .set_description(format!("The builder's window could not be opened.\n\n{error}\n\n{help}")).show();
}
