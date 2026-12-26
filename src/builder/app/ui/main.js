import { $, ask, guarded, invoke, listen, onClick, pickFiles } from "./common.js";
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
  $("version").textContent = `Version ${info.version}`;
  const found = info.root !== null;
  document.querySelectorAll("nav [data-page]").forEach((b) => (b.disabled = !found));
  if (!found) return show("locate");
  build.begin(info);
  miis.begin(info);
  show(info.built ? "play" : "build");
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
guarded(begin);
