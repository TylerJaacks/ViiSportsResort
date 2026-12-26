import { $, ask, el, guarded, invoke, onClick, toast } from "./common.js";

let busy = false;
let backups = [];
/** What each side has: its save's date, null without a save, or undefined when it cannot be reached. */
const saved = { pc: undefined, quest: undefined };
const place = (quest) => (quest ? "the Quest" : "this computer");
const date = (seconds) => new Date(seconds * 1000).toLocaleString(undefined, { dateStyle: "medium", timeStyle: "short" });

export function enter() {
  return load();
}

function render() {
  $("back-up-pc").disabled = busy || !saved.pc;
  $("back-up-quest").disabled = busy || !saved.quest;
  $("to-quest").disabled = busy || !saved.pc || saved.quest === undefined;
  $("to-pc").disabled = busy || !saved.quest || saved.pc === undefined;
  $("saves-reload").disabled = busy;
  $("no-backups").hidden = backups.length > 0;
  $("save-list").replaceChildren(...backups.map((backup) => {
    const restore = (quest) => {
      const node = el("button", { textContent: quest ? "Restore to Quest" : "Restore here", disabled: busy || saved[quest ? "quest" : "pc"] === undefined });
      node.addEventListener("click", () => guarded(() => bringBack(backup, quest)));
      return node;
    };
    return el("li", {},
      el("div", {}, el("strong", { textContent: date(backup.time) }),
        el("small", { textContent: `From ${place(backup.quest)}${backup.automatic ? ", made before it was replaced" : ""}` })),
      el("div", { className: "row" }, restore(false), restore(true)));
  }));
}

async function side(quest) {
  const key = quest ? "quest" : "pc";
  const line = $(`save-${key}`);
  if (quest) line.textContent = "Looking for the headset…";
  try {
    const found = await invoke("save_side", { quest });
    saved[key] = found.saved;
    line.textContent = (found.saved === null ? "No save yet." : `Last saved ${date(found.saved)}.`)
      + (found.running ? " ViiSports is running: close it first." : "");
  } catch (error) {
    // Being without a headset is normal, so this is not a message that pops up.
    saved[key] = undefined;
    line.textContent = String(error);
  }
}

async function load() {
  if (busy) return;
  busy = true;
  render();
  try {
    backups = await invoke("save_backups");
    await Promise.all([side(false), side(true)]);
  } finally {
    busy = false;
    render();
  }
}

/** Runs something that takes a while, and shows what is there afterwards, also when it failed. */
async function work(command, args, done) {
  if (busy) return;
  busy = true;
  render();
  try {
    await invoke(command, args);
    toast(done);
  } finally {
    busy = false;
    await load();
  }
}

const replaced = (quest) =>
  `The save and all Miis on ${place(quest)} are replaced. If there are any, they are backed up first.`;

async function bringBack(backup, quest) {
  if (await ask(`Restore the backup of ${date(backup.time)}?`, replaced(quest), "Restore"))
    await work("save_restore", { name: backup.name, quest }, `Restored to ${place(quest)}.`);
}

async function copy(toQuest) {
  const [from, to] = toQuest ? ["pc", "quest"] : ["quest", "pc"];
  const older = saved[to] && saved[to] > saved[from] ? `\n\nThe save on ${place(toQuest)} is newer than the one you are copying.` : "";
  if (await ask(`Copy your save to ${place(toQuest)}?`, replaced(toQuest) + older, "Copy"))
    await work("save_transfer", { toQuest }, `Copied to ${place(toQuest)}.`);
}

onClick("back-up-pc", () => work("save_back_up", { quest: false }, "Backed up."));
onClick("back-up-quest", () => work("save_back_up", { quest: true }, "Backed up."));
onClick("to-quest", () => copy(true));
onClick("to-pc", () => copy(false));
onClick("saves-reload", load);
onClick("saves-folder", () => invoke("open", { what: "save-backups" }));
