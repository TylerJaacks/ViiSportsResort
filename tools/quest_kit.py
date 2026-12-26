#!/usr/bin/env python3
"""Makes tools/quest-kit: everything of the Quest app except the game, already compiled. With it the desktop builder
makes the app from the user's own disc without Android Studio, Gradle or CMake (src/builder/core/src/quest_build.rs).

    python tools/quest_kit.py

It runs the normal Quest build (src/android) with an empty stand-in for the game, in build/quest-kit, and takes the result
apart, so the kit has the same objects, flags and link order. No disc or fonts are needed. It does need tools/dawn-quest
(tools/build_dawn_quest.ps1), the Android SDK with NDK 29.0.14206865 and CMake 4.1.2, Java 17 to 21, and LLVM-MinGW in
tools/portable-tools. In the kit:

    kit.json              the flags for the translated game, the link command and a hash of the sources
    o/                    our own code and all libraries, compiled for Android arm64
    ViiSportsQuest.apk    the app without the game and without fonts, not signed
    licenses/             the licences of what is linked in

It refuses to finish if translated code, fonts or a path of this computer would end up in the kit.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KIT = ROOT / "tools" / "quest-kit"
WORK = ROOT / "build/quest-kit"
CXX = WORK / "cxx/Debug"
APK = WORK / "app/outputs/apk/debug/app-debug.apk"
SDL = ROOT / "src/android/app/libs/SDL3-3.4.4.aar"
SDL_ZIP = "https://github.com/libsdl-org/SDL/releases/download/release-3.4.4/SDL3-devel-3.4.4-android.zip"
SDL_HASH = "8652e2b16a7644fb6a755f9a12590f87ae1932f46755485f96c5bd5a4555ce7e"
DEPS = ROOT / "build/quest-deps/cmake"
OBJCOPY = ROOT / "tools/portable-tools/llvm-mingw/bin/llvm-objcopy.exe"
NDK = "29.0.14206865"
SCHEMA = 1
LIBS = "lib/arm64-v8a/"
FONTS = "assets/runtime_resources/font_"
# What the link command names, for each part of the game that the builder compiles itself.
GAME = re.compile(r"/mkw_base_registration\.dir/|/libmkw_base_shared\.a$|/mkw_base_sensitive\.dir/|"
                  r"/(data_sections_init|guest_symbol_table)[^/]*\.o$")
SYSTEM_LIB = re.compile(r"/sysroot/usr/lib/aarch64-linux-android/29/lib(\w+)\.so$")


def sources_hash():
    """Of all sources that the kit's objects and the translated game are compiled from."""
    names = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", "src/runtime",
                            "src/aurora-main", "src/android"], cwd=ROOT, check=True, capture_output=True).stdout.decode()
    total = hashlib.sha256()
    for name in sorted(filter(None, names.split("\0"))):
        if (ROOT / name).is_file():
            data = (ROOT / name).read_bytes().replace(b"\r\n", b"\n")
            total.update(f"{name}\0{hashlib.sha256(data).hexdigest()}\n".encode())
    return total.hexdigest()


def newest_build():
    found = [f.parent for f in CXX.glob("*/arm64-v8a/build.ninja")]
    # Every change of a Gradle setting makes another folder.
    used = [f for f in found if (f / "viisports-runtime/libmkw_base_shared.a").is_file()]
    if not used or not APK.is_file():
        sys.exit("The Quest build left nothing to take apart")
    return max(used, key=lambda f: (f / "viisports-runtime/libmkw_base_shared.a").stat().st_mtime)


def sdk():
    return Path(os.environ.get("ANDROID_HOME") or Path(os.environ["LOCALAPPDATA"]) / "Android/Sdk")


def java():
    """Android Studio's Java, or the one of JAVA_HOME. The Android plugin needs 17 to 21."""
    studio = Path(os.environ["ProgramFiles"]) / "Android"
    found = [d for d in (studio / "Android Studio/jbr", studio / "Android Studio1/jbr") if (d / "bin/java.exe").is_file()]
    return str(found[0]) if found else os.environ.get("JAVA_HOME") or sys.exit("Install Android Studio, or set JAVA_HOME to a Java 17 to 21")


def fetch_sdl():
    if not SDL.is_file():
        print(f"Downloading {SDL_ZIP}", flush=True)
        WORK.mkdir(parents=True, exist_ok=True)
        archive, _ = urllib.request.urlretrieve(SDL_ZIP, WORK / "sdl.zip")
        with zipfile.ZipFile(archive) as release:
            data = release.read(SDL.name)
        if hashlib.sha256(data).hexdigest() != SDL_HASH:
            sys.exit("The downloaded SDL is not the expected file")
        SDL.parent.mkdir(parents=True, exist_ok=True)
        SDL.write_bytes(data)


def stand_in():
    """The files of a translated game that has nothing in it."""
    config = (ROOT / "projects/wsr/recomp.yml").read_text("utf-8")
    if not re.search(r"^  region: P$", config, re.M):
        sys.exit("The guest region below is only right for PAL")
    base = {name: re.search(rf"^  {name}: (0x[0-9A-F]{{8}})", config, re.M)[1] for name in ("sda_base", "sda2_base")}
    out = WORK / "generated"
    files = {
        "RuntimeConfig.h": f"""#pragma once
#include <cstdint>
namespace RuntimeConfig {{
constexpr uint32_t SDA1_BASE = {base["sda_base"]}u;
constexpr uint32_t SDA2_BASE = {base["sda2_base"]}u;
}}
""",
        "data_sections_init.cpp": "",
        "guest_symbol_table.cpp": "",
        "build_shards/shard_0.cpp": "",
        "build_shards/registration_0.cpp": "",
        "build_shards/shards.cmake": f"""set(MKW_TRANSLATED_GUEST_REGION 0)
set(MKW_BASE_COMMON_SHARDS "{out.as_posix()}/build_shards/shard_0.cpp")
set(MKW_BASE_REGISTRATION_SOURCES "{out.as_posix()}/build_shards/registration_0.cpp")
""",
    }
    for name, text in files.items():
        file = out / name
        file.parent.mkdir(parents=True, exist_ok=True)
        if not file.is_file() or file.read_text("utf-8") != text:
            file.write_text(text, "utf-8")
    return out


def build_app():
    """So that the kit always has the current sources."""
    fetch_sdl()
    env = {**os.environ, "JAVA_HOME": java(), "ANDROID_HOME": str(sdk())}
    env.pop("ANDROID_SDK_ROOT", None)  # an old name for the same; Gradle refuses two different ones
    android = ROOT / "src/android"
    if subprocess.run([str(android / "gradlew.bat"), "assembleDebug", "-PvsWithoutGame=1", f"-PvsGeneratedDir={stand_in()}",
                       "--console=plain"], cwd=android, env=env).returncode:
        sys.exit("The Quest build failed")


class Ninja:
    def __init__(self, build):
        self.build = build
        self.text = (build / "build.ninja").read_text("utf-8")

    def statement(self, pattern):
        """The inputs and variables of the first build statement whose output matches."""
        found = re.search(rf"^build ([^\n]*?{pattern}): \S+ ([^\n]*)\n((?:  [^\n]*\n)+)", self.text, re.M)
        if not found:
            sys.exit(f"The Quest build has no {pattern}")
        inputs = re.split(r" \|\|? ", found[2])[0].replace("$:", ":").split()
        return inputs, dict(re.findall(r"^  (\w+) = ?(.*)$", found[3], re.M))

    def flags(self, pattern):
        """The compile flags, for a compiler that runs in the repository's root. Debug information, precompiled
        headers and folders that the released sources do not have are left out."""
        values = self.statement(pattern)[1]
        flags = values["DEFINES"].replace('\\"', '"').split() + values["FLAGS"].split()
        kept, skip = [], False
        for flag in flags:
            if flag == "-Winvalid-pch":
                break  # what follows only names the precompiled header
            if flag != "-g":
                kept.append(flag)
        for folder in re.findall(r"-I(\S+)", values["INCLUDES"]):
            folder = os.path.normpath(folder)
            if os.path.commonpath([folder, ROOT]) != str(ROOT):
                continue
            # The folder that the translated code is in, for the real game.
            name = "build" if Path(folder) == WORK else Path(folder).relative_to(ROOT).as_posix()
            if not name.startswith("build/") and f"-I{name}" not in kept:
                kept.append(f"-I{name}")
        return kept


def strip(source, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([str(OBJCOPY), "--strip-debug", str(source), str(target)], check=True)


def hide_paths(file):
    """Overwrites this computer's paths, which __FILE__ leaves in the objects, with as many other characters."""
    data = old = file.read_bytes()
    for path in (ROOT, Path.home()):
        for text in {str(path), path.as_posix(), str(path).replace("\\", "\\\\")}:
            data = re.sub(re.escape(text.encode()), b"ViiSports".ljust(len(text), b"_")[:len(text)], data, flags=re.I)
    if data != old:
        file.write_bytes(data)


def export_link(ninja, out):
    inputs, values = ninja.statement(r"/libmain\.so")
    link, copied = [], {}
    for item in inputs + values["LINK_LIBRARIES"].split():
        if item in ("|", "||"):
            continue
        if GAME.search("/" + item):
            if "{game}" not in link:
                link.append("{game}")
            continue
        system = SYSTEM_LIB.search(item)
        if system:
            item = f"-l{system[1]}"
        if item == "-pthread":
            continue  # part of Android's libc
        if item.startswith("-"):
            # The same system library is asked for by many of our own.
            if item not in link:
                link.append(item)
            continue
        source = Path(item) if Path(item).is_absolute() else ninja.build / item
        if source not in copied:
            if source.suffix == ".so":
                name = source.name  # added with the APK
            else:
                name = f"{len(copied):03d}_{source.name}"
                strip(source, out / "o" / name)
                hide_paths(out / "o" / name)
            copied[source] = "{kit}/o/" + name
        # A static library is named again where another one needs it. lld does not care about that order.
        if copied[source] not in link:
            link.append(copied[source])
    if "{game}" not in link:
        sys.exit("The link command has no place for the game")
    options = [o for o in values["LINK_FLAGS"].split() if o.startswith("-Wl,")]
    options = [part for o in options for part in o[4:].split(",") if not part.startswith(("--dependency-file", "--unresolved-symbols"))]
    return options, link


def export_apk(out):
    with zipfile.ZipFile(APK) as old, zipfile.ZipFile(out / "ViiSportsQuest.apk", "w") as new:
        for entry in old.infolist():
            name = entry.filename
            if name == LIBS + "libmain.so" or name.startswith((FONTS, "META-INF/")):
                continue
            data = old.read(entry)
            if name.startswith(LIBS) and name != LIBS + "libc++_shared.so":
                (out / "o" / Path(name).name).write_bytes(data)
            info = zipfile.ZipInfo(name, (1981, 1, 1, 1, 1, 2))
            info.compress_type = entry.compress_type
            new.writestr(info, data, compresslevel=9)


def licences(out):
    folder = out / "licenses"
    folder.mkdir()
    for source in sorted(DEPS.glob("*-src")):
        name = source.name.removesuffix("-src").replace("mkw_", "").replace("_upstream", "")
        if name == "sqlite3":
            continue  # public domain
        found = sorted(f for f in source.iterdir() if f.is_file() and re.match(r"(?i)licen[cs]e|copying", f.name))
        if not found:
            sys.exit(f"No licence found for {name}")
        for number, file in enumerate(found):
            shutil.copy(file, folder / f"{name}{number or ''}.txt")
    dawn = json.loads((ROOT / "tools/dawn-quest/aurora-dawn.json").read_text("utf-8-sig"))["SourceRevision"]
    sources = ROOT / "build/dawn-vulkan-work" / f"dawn-{dawn}"
    for name in ["dawn", "abseil-cpp", "spirv-tools/src", "spirv-headers/src", "vulkan-headers/src", "vulkan-utility-libraries/src"]:
        found = sorted((sources if name == "dawn" else sources / "third_party" / name).glob("LICENSE*"))
        if not found:
            sys.exit(f"No licence found for {name} in Dawn's sources")
        shutil.copy(found[0], folder / f"dawn-{name.split('/')[0]}.txt")
    with zipfile.ZipFile(SDL) as aar:
        (folder / "sdl3.txt").write_bytes(aar.read("META-INF/LICENSE.txt"))
    # The C++ runtime in the APK is from the NDK.
    shutil.copy(sdk() / "ndk" / NDK / "NOTICE.toolchain", folder / "ndk-libc++.txt")


def check(kit):
    """Refuses game data and this computer's paths. Also used for the released copy."""
    # These few functions are written by hand, for addresses that the translator does not reach.
    objects = [str(f) for f in (kit / "o").glob("*_*.o") if not f.name.endswith("_resort_unmapped_stubs.cpp.o")]
    symbols = subprocess.run([str(OBJCOPY.with_name("llvm-nm.exe")), "--defined-only", *objects],
                             check=True, capture_output=True, text=True).stdout
    if re.search(r"\b(kData_\w+|func_8[0-9A-Fa-f]{7})\b", symbols):
        sys.exit("Translated code or game data in the Quest kit")
    places = {p.lower().encode() for path in (ROOT, Path.home()) for p in (str(path), path.as_posix())}
    with zipfile.ZipFile(kit / "ViiSportsQuest.apk") as apk:
        bad = [n for n in apk.namelist() if n.endswith("libmain.so") or "font_" in n]
        parts = [(n, apk.read(n)) for n in apk.namelist()]
    if bad:
        sys.exit(f"Parts of the game in the Quest app: {bad}")
    parts += [(f.name, f.read_bytes()) for f in kit.rglob("*") if f.is_file()]
    for name, data in parts:
        data = data.lower()
        if any(p in data for p in places):
            sys.exit(f"A path of this computer is in {name}")


def main():
    build_app()
    build = newest_build()
    ninja = Ninja(build)
    out = KIT.with_name("quest-kit.partial")
    if out.exists():
        shutil.rmtree(out)
    (out / "o").mkdir(parents=True)
    options, link = export_link(ninja, out)
    export_apk(out)
    licences(out)
    kit = {
        "schema": SCHEMA,
        "ndk": NDK,
        "sources": sources_hash(),
        "pch": "src/runtime/include/guest_abi/guest_abi_pch.h",
        "translated": ninja.flags(r"/shard_\w+\.cpp\.o"),
        "data": ninja.flags(r"/data_sections_init\.cpp\.o"),
        "linkOptions": options,
        "link": link,
    }
    (out / "kit.json").write_text(json.dumps(kit, indent=1) + "\n", "utf-8")
    check(out)
    if KIT.exists():
        shutil.rmtree(KIT)
    out.rename(KIT)
    size = sum(f.stat().st_size for f in KIT.rglob("*") if f.is_file())
    print(f"{KIT} ({size / 1e6:.0f} MB)")


if __name__ == "__main__":
    main()
