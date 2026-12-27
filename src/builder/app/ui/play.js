import { $, el, guarded, invoke, onClick, pickFiles, toast } from "./common.js";
import { show } from "./main.js";

const options = [...document.querySelectorAll("#page-play [data-option]")];
let timer = null;
/** The setting being changed, which the poll leaves alone. */
let editing = null;
let starting = false;
let fixPage = "build";

function put(input, value) {
  if (input.type === "checkbox") {
    // Interpolation is a rate, of which 0 is off.
    input.checked = value !== "false" && value !== "0";
    return;
  }
  // A value from the game's own menu or a text editor that the list does not have.
  if (input.tagName === "SELECT" && ![...input.options].some((o) => o.value === value))
    input.append(el("option", { value, textContent: input.dataset.option === "refreshRate" ? `${value} Hz` : value }));
  input.value = value;
  showNumber(input);
}

function showNumber(input) {
  if (input.type === "range") input.previousElementSibling.textContent = `${input.value}%`;
}

const take = (input) =>
  input.type !== "checkbox" ? input.value : input.dataset.option === "interpolation" ? String(Number(input.checked)) : String(input.checked);

async function refresh() {
  const s = await invoke("play_status");
  if (s.running) starting = false;
  const busy = s.running || starting;
  const outdated = s.otherVersion !== null;
  $("play-status").textContent = s.running ? "Running. Have fun!" : starting ? "Starting…"
    : s.building ? "The builder is working on it." : s.problem ?? s.lastExit
    ?? (outdated ? `Ready, but the game is still from ${s.otherVersion ? `version ${s.otherVersion}` : "an older version"}. Build it again to update it.` : "Ready when you are.");
  $("play").disabled = busy || s.building || s.problem !== null;
  $("play").querySelector("span").textContent = s.running ? "Playing" : "Play";
  const fix = $("play-fix");
  fix.hidden = busy || (s.problem === null && !s.building && !outdated);
  fix.textContent = s.building ? "See progress" : s.needsMii ? "Make your Mii" : s.built ? "Open the Build page" : "Build your game";
  fixPage = s.needsMii && !s.building ? "miis" : "build";
  // The game writes the same file, so it is only changed while the game is closed.
  const locked = !s.built || busy || s.building;
  for (const input of options) {
    if (s.settings && input !== editing) put(input, s.settings[input.dataset.option]);
    input.disabled = locked || !s.settings;
  }
  $("options-hint").hidden = !s.built || !(locked || !s.settings);
  $("options-hint").textContent = s.settings ? "You can change these while the game is closed." : "Start the game once to get these.";
  $("game-folder").textContent = s.folder;
  $("change-game").disabled = busy || s.building;
  $("usual-game").hidden = s.usualFolder;
  $("usual-game").disabled = busy || s.building;
  $("open-game").disabled = !s.built;
  $("open-game-log").disabled = !s.hasLog;
}

async function poll() {
  await guarded(refresh);
  if (timer !== null) timer = setTimeout(poll, 1500);
}

export function enter() {
  leave();
  timer = 0;
  return poll();
}

export function leave() {
  clearTimeout(timer);
  timer = null;
}

onClick("play", async () => {
  starting = true;
  $("play").disabled = true;
  setTimeout(() => (starting = false), 5000);
  try {
    await invoke("play");
  } catch (error) {
    starting = false;
    throw error;
  } finally {
    await refresh();
  }
});
onClick("play-fix", () => show(fixPage));
onClick("open-game", () => invoke("open", { what: "game" }));
onClick("open-game-log", () => invoke("open", { what: "game-log" }));

async function changeFolder(folder) {
  await invoke("set_game_folder", { folder });
  await refresh();
  toast($("open-game").disabled ? "Now build the game into this folder." : "The game in this folder is used now.");
}
onClick("change-game", async () => {
  const folder = await pickFiles({ directory: true, title: "The folder with your game, or an empty one to build into" });
  if (folder) await changeFolder(folder);
});
onClick("usual-game", () => changeFolder(null));

for (const input of options) {
  input.addEventListener("input", () => {
    editing = input;
    showNumber(input);
  });
  input.addEventListener("change", () =>
    guarded(async () => {
      try {
        await invoke("set_option", { option: input.dataset.option, value: take(input) });
      } finally {
        editing = null;
        await refresh();
      }
    })
  );
}
