const { core, event, dialog } = window.__TAURI__;

export const $ = (id) => document.getElementById(id);
export const invoke = core.invoke;
export const listen = (name, handler) => event.listen(name, (e) => handler(e.payload));

/** Makes an element. Text goes in as text, never as HTML. */
export function el(tag, props = {}, ...children) {
  const node = Object.assign(document.createElement(tag), props);
  node.append(...children.filter((c) => c != null));
  return node;
}

export function icon(name, className = "") {
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  const use = document.createElementNS("http://www.w3.org/2000/svg", "use");
  use.setAttribute("href", `#i-${name}`);
  svg.setAttribute("class", className);
  svg.setAttribute("aria-hidden", "true");
  svg.append(use);
  return svg;
}

export function toast(text, error = false) {
  const node = el("div", { className: error ? "toast error" : "toast", textContent: text });
  $("toasts").append(node);
  setTimeout(() => node.remove(), error ? 12000 : 4000);
}

/** Runs an action and shows what went wrong, if anything did. */
export async function guarded(action) {
  try {
    return await action();
  } catch (error) {
    toast(String(error?.message ?? error), true);
  }
}

export const onClick = (id, action) => $(id).addEventListener("click", () => guarded(action));

export function ask(title, body, yes, no = "Cancel") {
  const box = $("dialog");
  box.querySelector("h2").textContent = title;
  box.querySelector(".body").textContent = body;
  $("dialog-yes").textContent = yes;
  $("dialog-no").textContent = no;
  box.returnValue = "no";
  box.showModal();
  $("dialog-yes").focus();
  return new Promise((resolve) => box.addEventListener("close", () => resolve(box.returnValue === "yes"), { once: true }));
}

export const pickFiles = (options) => dialog.open(options);
export const pickSave = (options) => dialog.save(options);

/** Two buttons of which one is pressed; calls back with whether it is the Quest one. */
export function segmented(id, changed) {
  const buttons = [...$(id).querySelectorAll("button")];
  for (const button of buttons)
    button.addEventListener("click", () => {
      if (button.getAttribute("aria-pressed") === "true") return;
      buttons.forEach((b) => b.setAttribute("aria-pressed", String(b === button)));
      guarded(() => changed(button.dataset.quest === "1"));
    });
}
