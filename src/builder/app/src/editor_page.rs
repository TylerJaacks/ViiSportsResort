//! Serves the Mii editor (mii-creator with our bridge, built on this PC) to a frame in the builder's window. It has
//! an origin of its own, so it cannot reach the builder's page, and may not use the network. `page_only` keeps it from the commands.
use std::borrow::Cow;
use std::fs;
use std::path::{Component, Path};
use tauri::http::{header, Response, StatusCode};
use viisports_core::{editor, Workspace};

// Names the scheme as well as 'self', which WebKit may not match for one it does not know.
const POLICY: &str = "default-src 'self' miieditor: blob: data:; \
    script-src 'self' miieditor: 'unsafe-inline' 'unsafe-eval' blob:; style-src 'self' miieditor: 'unsafe-inline'";

pub fn serve(ws: Option<&Workspace>, path: &str) -> Response<Cow<'static, [u8]>> {
    let relative = path.trim_start_matches('/');
    // The page's own files have plain names; anything else is refused.
    let plain = Path::new(relative).components().all(|c| matches!(c, Component::Normal(_))) && !relative.contains(['%', ':']);
    let data = ws.filter(|_| plain && !relative.is_empty()).and_then(|ws| fs::read(editor::site(ws).join(relative)).ok());
    let Some(data) = data else {
        return Response::builder().status(StatusCode::NOT_FOUND).body(Cow::Borrowed(&[][..])).unwrap();
    };
    Response::builder()
        .header(header::CONTENT_TYPE, mime(relative))
        .header(header::CONTENT_SECURITY_POLICY, POLICY)
        .header(header::CACHE_CONTROL, "no-cache")
        .body(Cow::Owned(data)).unwrap()
}

fn mime(path: &str) -> &'static str {
    match path.rsplit('.').next().unwrap_or("") {
        "html" => "text/html; charset=utf-8",
        "js" | "mjs" => "text/javascript",
        "css" => "text/css",
        "json" => "application/json",
        "wasm" => "application/wasm",
        "png" => "image/png",
        "jpg" | "jpeg" => "image/jpeg",
        "svg" => "image/svg+xml",
        "webp" => "image/webp",
        "gif" => "image/gif",
        "ico" => "image/x-icon",
        "mp3" => "audio/mpeg",
        "ogg" => "audio/ogg",
        "wav" => "audio/wav",
        "woff" => "font/woff",
        "woff2" => "font/woff2",
        "ttf" => "font/ttf",
        _ => "application/octet-stream",
    }
}
