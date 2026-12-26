//! Downloads the build tools of docs/guide/building.md into tools/, for scripts and GitHub Actions:
//! `cargo run -p viisports-core --example tools`

use viisports_core::{tools, Cancel, Workspace};

fn main() -> anyhow::Result<()> {
    let root = concat!(env!("CARGO_MANIFEST_DIR"), "/../../..");
    tools::install(&Workspace::new(root)?, tools::all(), &|line| println!("{line}"), &Cancel::default())
}
