//! Runs the builder's steps without its window, for testing a kit or a checkout from a terminal:
//! cargo run --release --example build -- <kit or checkout> [disc image] [--us-disc=<image>] [--smoke-test] [--list]
//! With --editor it only sets up the Mii editor, with --quest-data it only copies the game data to the headset.
use viisports_core::pipeline::{BuildOptions, Pipeline};
use viisports_core::{Cancel, Workspace};

fn main() -> anyhow::Result<()> {
    let (flags, paths): (Vec<_>, Vec<_>) = std::env::args().skip(1).partition(|a| a.starts_with("--"));
    let ws = Workspace::new(paths.first().map_or(".", String::as_str))?;
    if flags.iter().any(|f| f == "--editor") {
        return viisports_core::editor::build(&ws, &|line| println!("{line}"), &Cancel::default());
    }
    if flags.iter().any(|f| f == "--quest-data") {
        return viisports_core::quest::Headset::connect(&ws)?.send_data(&ws, &|line| println!("{line}"), &Cancel::default());
    }
    let options = BuildOptions {
        disc: paths.get(1).cloned().unwrap_or_default(),
        us_disc: flags.iter().find_map(|f| f.strip_prefix("--us-disc=")).unwrap_or_default().into(),
        smoke_test: flags.iter().any(|f| f == "--smoke-test"),
        ..Default::default()
    };
    let pipeline = Pipeline { ws: &ws, options: &options };
    for r in pipeline.requirements() {
        println!("[{}] {}: {}", if r.ok { "ok" } else { "--" }, r.name, r.detail);
    }
    for step in pipeline.steps() {
        println!("== {}{}", step.title, if step.done { " (done)" } else { "" });
        if !step.done && !flags.iter().any(|f| f == "--list") {
            let start = std::time::Instant::now();
            pipeline.run(step.id, &|line| println!("{line}"), &Cancel::default())?;
            println!("-- {} s", start.elapsed().as_secs());
        }
    }
    Ok(())
}
