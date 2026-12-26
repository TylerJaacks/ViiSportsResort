import { show } from "./main.js";
import { $, ask, el, guarded, icon, invoke, listen, onClick, pickFiles, pickSave, segmented, toast } from "./common.js";

// The Wii's twelve favourite colours, in order.
const COLORS = ["#D21E14", "#FF6E19", "#FFD820", "#78D220", "#007830", "#0A48B4", "#3CAADE", "#F55A7D", "#732DAD", "#483818", "#E0E0E0", "#181814"];
const EDITOR = navigator.userAgent.includes("Windows") ? "http://miieditor.localhost" : "miieditor://localhost";
const COLOR_NAMES = ["Red", "Orange", "Yellow", "Light green", "Green", "Blue", "Light blue", "Pink", "Purple", "Brown", "White", "Black"];
let quest = false;
let miis = [];
let faces = new Map(); // Mii ID -> picture
let busy = false;
let entered = false;
let frame = null;
let ready = false;
let editing = null; // { token, id } while the editor is open
let token = 0;
let reported = false; // one message per loaded editor: a bad resource file fails for every face

export function begin() {}

export async function enter() {
  await guarded(ownMii);
  if (entered) return;
  entered = true;
  await setUpEditor();
  await load(() => invoke("mii_list", { quest }));
}

/** Says so while the game waits for the player's own Mii, and leads back once it is there. */
async function ownMii() {
  const { needsMii } = await invoke("play_status");
  const waited = !$("own-mii").hidden;
  if (needsMii) $("own-mii").hidden = false;
  $("own-mii-play").hidden = needsMii || !waited;
  $("own-mii-title").textContent = needsMii ? "Make your own Mii to start playing" : "You have your own Mii";
}
onClick("own-mii-play", () => {
  $("own-mii").hidden = true;
  show("play");
});

// ---- list ------------------------------------------------------------------

/** Runs something that returns the new list, and shows it. */
async function load(action, done) {
  if (busy) return;
  busy = true;
  render();
  if (quest) $("mii-status").textContent = "Talking to the headset…";
  try {
    const list = await action();
    miis = list.miis;
    $("mii-status").textContent = !list.exists ? "There is no Mii database yet. The game or your first Mii makes one." : `${miis.length} of 100`;
    if (done) toast(done);
  } catch (error) {
    $("mii-status").textContent = "";
    throw error;
  } finally {
    busy = false;
    render();
  }
  drawFaces();
  await ownMii();
}

function button(label, action, props = {}) {
  const node = el("button", { textContent: label, disabled: busy, ...props });
  node.addEventListener("click", () => guarded(action));
  return node;
}

function card(mii) {
  const { nickname, creator, numbers } = mii.fields;
  const face = el("div", { className: "face" }, faces.has(mii.id) ? el("img", { src: faces.get(mii.id), alt: "" }) : icon("mii"));
  const item = el("li", { className: "mii" }, face, el("strong", { textContent: nickname || "No name" }),
    el("small", { textContent: creator ? `by ${creator}` : " " }),
    el("div", { className: "row" },
      ready ? button("Edit", () => edit(mii.id, mii.fields, 0)) : null,
      button("Export", () => save(mii)), button("Delete", () => remove(mii))));
  item.dataset.id = mii.id;
  item.style.setProperty("--color", COLORS[Math.min(numbers.favoriteColor, 11)]);
  return item;
}

/** Makes a Mii with an ordinary face, for when the editor is not set up. */
function quickCard() {
  const name = el("input", { maxLength: 10, placeholder: "Name", ariaLabel: "Name", disabled: busy });
  const color = el("select", { ariaLabel: "Favourite colour", disabled: busy },
    ...COLOR_NAMES.map((textContent, value) => el("option", { textContent, value })));
  const make = (female) =>
    load(() => invoke("mii_quick", { quest, name: name.value, female, color: Number(color.value) }), "Your Mii is ready.");
  return el("li", { className: "mii new" }, el("strong", { textContent: "New Mii" }), name, color,
    el("div", { className: "row" }, button("Male", () => make(false)), button("Female", () => make(true))));
}

function render() {
  const add = miis.length >= 100 ? [] : !ready ? [quickCard()]
    : [el("li", { className: "mii new" }, icon("plus"), el("strong", { textContent: "New Mii" }),
        el("div", { className: "row" }, button("Male", () => edit(null, null, 0)), button("Female", () => edit(null, null, 1))))];
  $("miis").replaceChildren(...add, ...miis.map(card));
  for (const id of ["mii-import", "mii-reload", "editor-resource", "editor-build"]) $(id).disabled = busy;
  document.querySelectorAll("#mii-source button").forEach((b) => (b.disabled = busy));
}

async function remove(mii) {
  const name = mii.fields.nickname || "this Mii";
  if (await ask(`Delete ${name}?`, "Game saves that use this Mii will no longer find it. A backup of the list is kept.", "Delete"))
    await load(() => invoke("mii_delete", { quest, id: mii.id }), "Deleted. The old list is in the backups folder.");
}

async function save(mii) {
  const name = mii.fields.nickname.replace(/[\\/:*?"<>|\u0000-\u001f]/g, "").trim() || "Mii";
  const file = await pickSave({ defaultPath: `${name}.rsd`, filters: [{ name: "Wii Mii", extensions: ["rsd"] }] });
  if (!file) return;
  await invoke("mii_export", { quest, id: mii.id, file });
  toast("Exported.");
}

onClick("mii-import", async () => {
  const files = await pickFiles({ multiple: true, filters: [{ name: "Wii Mii", extensions: ["rsd", "rcd", "mii", "miigx"] }, { name: "All files", extensions: ["*"] }] });
  if (files?.length) await load(() => invoke("mii_import", { quest, files }), "Imported.");
});
onClick("mii-reload", () => load(() => invoke("mii_list", { quest })));
onClick("mii-backups", () => invoke("open", { what: "backups" }));
segmented("mii-source", (value) => {
  quest = value;
  miis = [];
  return load(() => invoke("mii_list", { quest }));
});

// ---- editor ----------------------------------------------------------------

async function setUpEditor() {
  const status = await invoke("editor_status");
  $("mii-source").hidden = !status.quest;
  const complete = status.built && status.resource;
  $("editor-setup").hidden = complete;
  $("need-resource").classList.toggle("ready", status.resource);
  $("need-editor").classList.toggle("ready", status.built);
  $("editor-resource").textContent = status.resource ? "Change" : "Choose file";
  reported = false;
  frame?.remove();
  frame = null;
  ready = false;
  if (!complete) return render();
  frame = el("iframe", { src: `${EDITOR}/index.html`, title: "Mii editor" });
  $("editor").hidden = false;
  $("editor").className = "away";
  $("editor").replaceChildren(frame);
}

const post = (message) => frame.contentWindow.postMessage(message, "*");

function drawFaces() {
  if (ready && miis.length) post({ type: "icons", miis: miis.map((m) => ({ slot: m.id, mii: m.fields })) });
}

function edit(id, mii, gender) {
  if (!ready || editing || busy) return;
  editing = { token: ++token, id };
  $("editor").className = "";
  post({ type: "edit", token, gender, mii });
  frame.focus();
}

async function closed(message) {
  const { id } = editing;
  editing = null;
  $("editor").className = "away";
  if (!message.saved) return;
  const fields = message.mii;
  const problems = await invoke("mii_check", { fields });
  if (problems.length && !(await ask("A Wii Mii cannot hold all of that", `• ${problems.join("\n• ")}`, "Save with those replaced", "Don't save"))) return;
  await load(() => invoke("mii_save", { quest, id, fields }), "Saved. The old list is in the backups folder.");
}

window.addEventListener("message", (e) => {
  // Only the editor's frame: it runs code that is not ours.
  if (!frame || e.source !== frame.contentWindow) return;
  const message = e.data;
  guarded(async () => {
    if (message.type === "ready") {
      ready = true;
      render();
      drawFaces();
    } else if (message.type === "icon" && String(message.data).startsWith("data:image/")) {
      faces.set(message.slot, message.data);
      const face = document.querySelector(`#miis [data-id="${CSS.escape(message.slot)}"] .face`);
      face?.replaceChildren(el("img", { src: message.data, alt: "" }));
    } else if (message.type === "closed" && message.token === editing?.token) {
      await closed(message);
    } else if (message.type === "error") {
      await invoke("editor_error", { message: String(message.message) });
      if (!reported) toast("The Mii editor reported an error. Try your FFLResHigh.dat again; details are in build/logs/mii-editor.log.", true);
      reported = true;
      $("editor-setup").hidden = false; // so another file can be chosen
    }
  });
});

onClick("editor-resource", async () => {
  const file = await pickFiles({ title: "Choose FFLResHigh.dat", filters: [{ name: "Mii resource", extensions: ["dat"] }] });
  if (!file) return;
  await invoke("editor_resource", { file });
  await setUpEditor();
});
onClick("editor-build", async () => {
  await invoke("editor_setup");
  busy = true;
  $("editor-line").textContent = "Starting…";
  render();
});
listen("editor", async (e) => {
  if (e.type === "log") $("editor-line").textContent = e.lines.at(-1);
  if (e.type !== "done") return;
  busy = false;
  $("editor-line").textContent = e.error ?? (e.cancelled ? "Stopped." : "");
  await guarded(setUpEditor);
  render();
});
