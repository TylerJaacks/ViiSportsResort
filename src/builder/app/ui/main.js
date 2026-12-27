import { $, ask, guarded, invoke, listen, onClick, pickFiles, toast } from "./common.js";
import * as build from "./build.js";
import * as miis from "./miis.js";
import * as play from "./play.js";
import * as saves from "./saves.js";

const pages = { play, build, miis, saves };

export function show(name) {
  for (const button of document.querySelectorAll("nav [data-page]")) {
    if (button.dataset.page === name) button.setAttribute("aria-current", "page");
    else button.removeAttribute("aria-current");
  }
  for (const page of document.querySelectorAll("main > section")) page.hidden = page.id !== `page-${name}`;
  for (const [key, page] of Object.entries(pages)) if (key !== name) page.leave?.();
  guarded(() => pages[name]?.enter());
}

async function begin() {
  const info = await invoke("start");
  $("version").textContent = `Public beta ${info.version}`;
  const found = info.root !== null;
  document.querySelectorAll("nav [data-page]").forEach((b) => (b.disabled = !found));
  if (!found) return show("locate");
  build.begin(info);
  miis.begin(info);
  // After an update the game has to be built again, and the Build page says so.
  show(info.built && !info.updated ? "play" : "build");
  if (info.updated) toast(`Updated to version ${info.version}.`);
}

document.querySelectorAll("nav [data-page]").forEach((b) => b.addEventListener("click", () => show(b.dataset.page)));
onClick("locate", async () => {
  const folder = await pickFiles({ directory: true, title: "The kit folder, or a clone of the ViiSports repository" });
  if (!folder) return;
  await invoke("choose_workspace", { folder });
  await begin();
});
listen("close-requested", async () => {
  if ($("dialog").open) return;
  if (await ask("Stop and close?", "The builder is still working. Finished steps are kept.", "Stop and close", "Keep going")) await invoke("quit");
});

// ---- updates ---------------------------------------------------------------

let release = null;

function notice(detail, busy = false) {
  $("update").querySelector("strong").textContent = `Version ${release.version} is out`;
  $("update").querySelector("small").textContent = detail;
  $("update").disabled = busy;
  $("update").hidden = false;
}

const idle = () => notice(release.canInstall ? "Update" : "Get it on GitHub");

/** Without internet, or when GitHub does not answer, there is simply no notice. */
async function lookForUpdate() {
  release = await invoke("new_release").catch(() => null);
  if (release) idle();
}

onClick("update", async () => {
  if (!release.canInstall) return invoke("open_release");
  if (!(await ask(`Update to version ${release.version}?`, "The builder downloads it, replaces itself and starts again. " +
      "Your game, saves, Miis and backups stay. Afterwards, build the game again to update that too.", "Update", "Not now"))) return;
  notice("Starting…", true);
  try {
    await invoke("update");
  } catch (error) {
    idle();
    throw error;
  }
});
listen("update", (e) => {
  if (e.type === "log") {
    const percent = e.lines.findLast((l) => l.startsWith("  "));
    notice(percent ? `Downloading, ${percent.trim()}` : e.lines.at(-1), true);
    if (e.lines.some((l) => l.startsWith("Unpacking"))) notice(e.lines.at(-1), true);
  } else if (e.type === "done" && (e.error || e.cancelled)) {
    idle();
    if (e.error) toast(e.error, true);
  }
});

guarded(begin).then(lookForUpdate);
