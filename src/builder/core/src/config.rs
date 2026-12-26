use anyhow::Result;
use std::fs;
use std::path::PathBuf;

/// Reads and changes single values of the game's Config.toml and leaves the rest of the file alone.
pub struct GameConfig {
    path: PathBuf,
}

impl GameConfig {
    pub fn new(path: PathBuf) -> Self {
        Self { path }
    }

    fn lines(&self) -> Result<Vec<String>> {
        if !self.path.exists() {
            return Ok(Vec::new());
        }
        let text = fs::read_to_string(&self.path)?;
        Ok(text.trim_start_matches('\u{feff}').lines().map(str::to_owned).collect())
    }

    pub fn exists(&self) -> bool {
        self.path.is_file()
    }

    /// The value as it is written, without the quotes of a string.
    pub fn get(&self, section: &str, key: &str) -> Result<Option<String>> {
        let lines = self.lines()?;
        let (_, Some(line)) = locate(&lines, section, key) else { return Ok(None) };
        let (from, to) = value_range(&lines[line], key).unwrap();
        Ok(Some(lines[line][from..to].trim_matches(['"', '\'']).to_owned()))
    }

    /// `value` is TOML: a string brings its own quotes.
    pub fn set(&self, section: &str, key: &str, value: &str) -> Result<()> {
        let mut lines = self.lines()?;
        match locate(&lines, section, key) {
            (_, Some(line)) => {
                let (from, to) = value_range(&lines[line], key).unwrap();
                lines[line].replace_range(from..to, value);
            }
            (Some(header), None) => lines.insert(header + 1, format!("{key} = {value}")),
            (None, None) => {
                if lines.last().is_some_and(|l| !l.trim().is_empty()) {
                    lines.push(String::new());
                }
                lines.push(format!("[{section}]"));
                lines.push(format!("{key} = {value}"));
            }
        }
        write_atomic(&self.path, (lines.join("\n") + "\n").as_bytes())
    }
}

/// Writes through a temporary file, so a crash never leaves half a file.
pub fn write_atomic(path: &std::path::Path, data: &[u8]) -> Result<()> {
    if let Some(folder) = path.parent() {
        fs::create_dir_all(folder)?;
    }
    let mut temporary = path.as_os_str().to_owned();
    temporary.push(".tmp");
    fs::write(&temporary, data)?;
    fs::rename(&temporary, path)?;
    Ok(())
}

/// Where the value of `key = value` is in the line, if the line sets that key.
fn value_range(line: &str, key: &str) -> Option<(usize, usize)> {
    let rest = line.trim_start().strip_prefix(key)?.trim_start().strip_prefix('=')?.trim_start();
    let from = line.len() - rest.len();
    let quoted = rest.chars().next().filter(|c| matches!(c, '"' | '\'')).and_then(|q| rest[1..].find(q)).map(|end| end + 2);
    let length = quoted.or_else(|| rest.find(|c: char| c.is_whitespace() || c == '#')).unwrap_or(rest.len());
    (length > 0).then_some((from, from + length))
}

/// The lines of the section's header and of the key in it.
fn locate(lines: &[String], section: &str, key: &str) -> (Option<usize>, Option<usize>) {
    let mut header = None;
    for (i, line) in lines.iter().enumerate() {
        if let Some(table) = line.trim_start().strip_prefix('[') {
            if header.is_some() {
                break;
            }
            let name = table.trim_start_matches('[').split(']').next().unwrap_or("").trim();
            if name == section {
                header = Some(i);
            }
        } else if header.is_some() && value_range(line, key).is_some() {
            return (header, Some(i));
        }
    }
    (header, None)
}
