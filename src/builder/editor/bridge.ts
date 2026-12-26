// ViiSports' entry point for mii-creator. The builder copies this into the fetched mii-creator source (src/)
// and bundles it: it opens their editor on demand and talks to the builder's page, whose frame it runs in. No mii-creator code is kept
// in this repository.
import LazyLoad from "vanilla-lazyload";
import Mii from "./class/MiiData";
import { MiiEditor } from "./class/MiiEditor";
import { EmptyMiiCreatorV4Data, MiiCreatorV4Data } from "./class/struct/MiiCreatorV4Data";
import { getMiiIcon } from "./ui/pages/Library";
import { updateSettings } from "./ui/pages/Settings";
import { getSoundManager } from "./class/audio/SoundManager";
import { prepareFFLAsync } from "./util/FFLLoader";
import { dataToBase64 } from "./util/dataConvert";

type Fields = { nickname: string; creator: string; numbers: Record<string, number> };

(window as any).LazyLoad = new LazyLoad(); // the editor's lists expect the page to provide this
// The builder's page checks that messages come from this frame; nothing in them is secret.
const host = { postMessage: (message: unknown) => window.parent.postMessage(message, "*") };
const idle = () => document.getElementById("idle")!;

function toBase64(fields: Fields): string {
  const data = EmptyMiiCreatorV4Data();
  Object.assign(data, fields.numbers);
  data.nickname = fields.nickname;
  data.creator = fields.creator;
  data.createId = new Uint8Array(10);
  data.createId[0] = 0x80; // an ordinary Mii, not a "special" one
  return dataToBase64(MiiCreatorV4Data.pack(data));
}

function toFields(base64: string): Fields {
  const mii = new Mii(base64);
  const numbers: Record<string, number> = {};
  for (const [key, value] of Object.entries(mii)) {
    if (typeof value === "number") numbers[key] = value;
  }
  return { nickname: mii.nickname, creator: mii.creator, numbers };
}

async function handle(message: any) {
  if (message.type === "edit") {
    idle().hidden = true;
    new MiiEditor(
      message.gender,
      (result: string, save?: boolean) => {
        idle().hidden = false;
        host.postMessage({
          type: "closed",
          token: message.token,
          saved: save !== false,
          mii: toFields(result)
        });
      },
      message.mii ? toBase64(message.mii) : undefined
    );
  } else if (message.type === "icons") {
    for (const entry of message.miis) {
      const icon = await getMiiIcon(new Mii(toBase64(entry.mii)), "builder", "face", 128, 0, false);
      host.postMessage({ type: "icon", slot: entry.slot, data: icon.url });
    }
  }
}

function fail(error: unknown) {
  host.postMessage({ type: "error", message: String((error as Error)?.stack ?? error) });
}

window.addEventListener("error", (e) => fail(e.error ?? e.message));
window.addEventListener("unhandledrejection", (e) => fail(e.reason));

(async () => {
  await updateSettings(true);
  getSoundManager().setVolume(0.2);
  await prepareFFLAsync();
  // One message at a time: icon rendering and the editor share a renderer.
  let queue = Promise.resolve();
  window.addEventListener("message", (e: MessageEvent) => {
    if (e.source !== window.parent) return;
    queue = queue.then(() => handle(e.data)).catch(fail);
  });
  idle().textContent = "Choose Add or Edit to open the Mii editor.";
  host.postMessage({ type: "ready" });
})().catch(fail);
