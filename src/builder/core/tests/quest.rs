use std::fs::{self, File};
use std::io::{Read, Write};
use viisports_core::pipeline::{BuildOptions, Pipeline, FONT_NAMES};
use viisports_core::process::Cancel;
use viisports_core::quest::{install_problem, missing_data, same_files, Missing};
use viisports_core::{apk, ndk, quest_build, workspace, Workspace};
use zip::write::SimpleFileOptions;
use zip::{CompressionMethod, ZipArchive, ZipWriter};

/// A released builder with a small Quest kit and the translator's lists.
fn kit() -> (tempfile::TempDir, Workspace) {
    let temp = tempfile::tempdir().unwrap();
    let root = temp.path().join("App/kit");
    let put = |name: &str, text: &str| {
        fs::create_dir_all(root.join(name).parent().unwrap()).unwrap();
        fs::write(root.join(name), text).unwrap();
    };
    put("projects/wsr/recomp.yml", "");
    put(workspace::KIT_MARKER, "1.0");
    put("tools/quest-kit/kit.json", &format!(r#"{{"schema":1,"ndk":"{}","sources":"","pch":"src/pch.h",
        "translated":["-O2"],"data":["-O3","-std=gnu++20"],"linkOptions":["--no-undefined"],
        "link":["{{kit}}/o/000_a.o","{{game}}","-llog","{{kit}}/o/001_b.a"]}}"#, ndk::VERSION));
    put("build/generated/build_shards/shards.cmake", "set(MKW_BASE_COMMON_SHARDS\n  \"D:/x y/build/generated/build_shards/base_common/shard_1.cpp\"\n)\n\
        set(MKW_BASE_REGISTRATION_SOURCES\n  \"D:/x y/build/generated/build_shards/base_registration/registration_0.cpp\"\n)\n\
        set(MKW_RETRO_REWIND_SHARDS\n  \"D:/x y/build/generated/build_shards/other/no.cpp\"\n)\n");
    put("build/generated/data_sections_init_blobs.S", ".section .rdata,\"dr\"\n.incbin \"a.bin\"\n");
    put("build/generated/data_sections_init_blobs/a.bin", "x");
    let ws = Workspace::new(&root).unwrap();
    (temp, ws)
}

#[test]
fn a_released_builder_makes_the_quest_app_without_cmake() {
    let (_temp, ws) = kit();
    let options = BuildOptions { quest: true, install: true, push_data: true, launch: true, ..Default::default() };
    let pipeline = Pipeline { ws: &ws, options: &options };
    let ids: Vec<_> = pipeline.steps().iter().map(|s| s.id).collect();
    assert_eq!(ids, ["tools", "extract", "translate", "compile-quest", "package", "install", "push", "launch"]);
    // The fonts go in the app, so it cannot be made without them.
    let fonts = |p: &Pipeline| p.requirements().into_iter().find(|r| r.id == "fonts").unwrap();
    assert!(!fonts(&pipeline).ok && !fonts(&pipeline).optional);
    assert!(fonts(&Pipeline { ws: &ws, options: &BuildOptions::default() }).optional);

    fs::remove_file(ws.at("tools/quest-kit/kit.json")).unwrap();
    assert!(!Pipeline::quest_available(&ws));
}

#[test]
fn american_text_is_a_step_only_when_it_is_wanted() {
    let (_temp, ws) = kit();
    let ids = |us_disc: &str| {
        let options = BuildOptions { us_disc: us_disc.into(), ..Default::default() };
        Pipeline { ws: &ws, options: &options }.steps().iter().map(|s| (s.id, s.done)).collect::<Vec<_>>()
    };
    assert!(ids("").iter().all(|s| s.0 != "us-text"));
    assert_eq!(ids("usa.rvz")[1..3], [("extract", false), ("us-text", false)]);
    fs::create_dir_all(ws.at("build/extracted/text_us/EN/Message")).unwrap();
    fs::write(ws.at("build/extracted/text_us/EN/Message/message.carc"), "x").unwrap();
    assert_eq!(ids("")[2], ("us-text", true));
}

#[test]
fn american_text_goes_to_the_headset_without_the_rest() {
    let disc = "5 ./sys/main.dol\n7 ./files/a.bin\n";
    let text = "9 ./text_us/EN/Message/message.carc\n";
    let both = format!("{text}{disc}");
    assert_eq!(missing_data(&both, &both), Missing::Nothing);
    assert_eq!(missing_data(&both, disc), Missing::UsText);
    assert_eq!(missing_data(&both, &both.replace("9 ", "8 ")), Missing::UsText);
    assert_eq!(missing_data(&both, "5 ./sys/main.dol"), Missing::All);
    assert_eq!(missing_data(&both, ""), Missing::All);
    // Without the text here, the headset's own stays only until the next full copy, as with any other file.
    assert_eq!(missing_data(disc, &both), Missing::All);
}

#[test]
fn the_build_file_compiles_the_game_and_links_it_in_its_place() {
    let (_temp, ws) = kit();
    quest_build::prepare(&ws, 3).unwrap();
    let text = fs::read_to_string(ws.at(quest_build::NINJA_FILE)).unwrap();
    assert!(text.contains("depth = 3"));
    assert!(text.contains("build build/quest/o/shard_1.cpp.o: translated build/generated/build_shards/base_common/shard_1.cpp | build/quest/game.pch"));
    assert!(!text.contains("no.cpp") && !text.contains("x y"));
    let line = text.lines().find(|l| l.starts_with("  line = ")).unwrap();
    let at = |part: &str| line.find(part).unwrap_or_else(|| panic!("no {part} in {line}"));
    let order = ["tools/quest-kit/o/000_a.o", "registration_0.cpp.o", "data_blobs.S.o", "--start-lib", "shard_1.cpp.o", "--end-lib", "-llog", "001_b.a", "crtend_so.o"];
    assert!(order.windows(2).all(|w| at(w[0]) < at(w[1])));
    let data = fs::read_to_string(ws.at("build/quest/data_blobs.S")).unwrap();
    assert!(data.contains(".section .rodata,\"a\",@progbits") && !data.contains(".rdata"));

    // Nothing is written again without a change, or everything would compile again.
    let time = || ws.at("build/quest/data_blobs.S").metadata().unwrap().modified().unwrap();
    let before = time();
    quest_build::prepare(&ws, 3).unwrap();
    assert_eq!(time(), before);
}

#[test]
fn an_app_is_aligned_and_signed_with_a_key_that_stays() {
    let temp = tempfile::tempdir().unwrap();
    let at = |name: &str| temp.path().join(name);
    let mut zip = ZipWriter::new(File::create(at("template.apk")).unwrap());
    let method = |m| SimpleFileOptions::default().compression_method(m);
    zip.start_file("classes.dex", method(CompressionMethod::Deflated)).unwrap();
    zip.write_all(&[7; 5000]).unwrap();
    zip.start_file("lib/arm64-v8a/libSDL3.so", method(CompressionMethod::Stored)).unwrap();
    zip.write_all(b"sdl").unwrap();
    zip.start_file("resources.arsc", method(CompressionMethod::Stored)).unwrap();
    zip.write_all(b"resources").unwrap();
    zip.finish().unwrap();
    fs::write(at("game"), vec![3; (1 << 20) + 5]).unwrap();

    let key = apk::Key::load_or_make(&at("home/debug.keystore")).unwrap();
    let store = fs::read(at("home/debug.keystore")).unwrap();
    apk::make(&at("template.apk"), &[("lib/arm64-v8a/libmain.so", &at("game"))], &at("out.apk"), &key).unwrap();
    let mut out = ZipArchive::new(File::open(at("out.apk")).unwrap()).unwrap();
    assert_eq!(out.len(), 4);
    for (name, size) in [("lib/arm64-v8a/libmain.so", 16384), ("lib/arm64-v8a/libSDL3.so", 16384), ("resources.arsc", 4)] {
        assert_eq!(out.by_name(name).unwrap().data_start() % size, 0, "{name}");
    }
    let mut data = Vec::new();
    out.by_name("classes.dex").unwrap().read_to_end(&mut data).unwrap();
    assert_eq!(data, [7; 5000]);
    let directory = out.central_directory_start() as usize;
    assert_eq!(&fs::read(at("out.apk")).unwrap()[directory - 16..directory], b"APK Sig Block 42");

    // The same key and the same files make the same app.
    let again = apk::Key::load_or_make(&at("home/debug.keystore")).unwrap();
    assert_eq!(fs::read(at("home/debug.keystore")).unwrap(), store);
    apk::make(&at("template.apk"), &[("lib/arm64-v8a/libmain.so", &at("game"))], &at("again.apk"), &again).unwrap();
    assert!(fs::read(at("out.apk")).unwrap() == fs::read(at("again.apk")).unwrap());

    // A key that cannot be read is never replaced: apps signed with it could not be updated any more.
    fs::write(at("broken"), "no key").unwrap();
    assert!(apk::Key::load_or_make(&at("broken")).is_err());
    assert_eq!(fs::read(at("broken")).unwrap(), b"no key");
}

#[test]
fn packaging_needs_the_compiled_game() {
    let (_temp, ws) = kit();
    fs::create_dir_all(ws.game_out()).unwrap();
    for font in FONT_NAMES {
        fs::write(ws.game_out().join(font), "").unwrap();
    }
    assert!(!quest_build::is_compiled(&ws));
    let cancel = Cancel::default();
    cancel.cancel();
    assert!(quest_build::package(&ws, &|_| {}, &cancel).is_err());
    assert!(!ws.quest_app().exists());
}

#[test]
fn headset_answers_are_understood() {
    assert!(same_files("3 ./a\n10 ./files/b\n", "10 ./files/b\r\n3 ./a"));
    assert!(!same_files("3 ./a\n10 ./files/b\n", "3 ./a"));
    assert!(!same_files("3 ./a\n", "4 ./a"));
    assert!(install_problem("Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: ...]").contains("Back up its save"));
}

#[test]
fn the_key_of_androids_own_tools_comes_first() {
    let temp = tempfile::tempdir().unwrap();
    let [sdk, home] = ["sdk", "home"].map(|f| temp.path().join(f));
    let folders = [None, Some(sdk.clone()), Some(home.clone())];
    assert_eq!(apk::first_key(&folders), home.join("debug.keystore"));
    for folder in [&home, &sdk] {
        fs::create_dir_all(folder).unwrap();
        fs::write(folder.join("debug.keystore"), "").unwrap();
        assert_eq!(apk::first_key(&folders), folder.join("debug.keystore"));
    }
}
