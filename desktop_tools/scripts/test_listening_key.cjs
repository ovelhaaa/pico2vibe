// Exercise the real folder and reveal handlers without audio hardware.
const assert = require("node:assert/strict");

class Element {
  value = "";
  classList = { toggle() {} };
  appendChild() {}
  addEventListener(type, handler) { this[type] = handler; }
}
const elements = {};
global.document = {
  getElementById: id => (elements[id] ??= new Element()),
  createElement: () => new Element(),
};
global.window = {
  addEventListener() {},
  confirm: () => true,
  AudioContext: class { decodeAudioData() { return { duration: 1 }; } },
};
require("../listening/app.js");

async function reveal(packId, keyId, expected) {
  const jsonFile = (name, data) => ({
    webkitRelativePath: "pack/" + name, text: async () => JSON.stringify(data),
  });
  const files = [
    jsonFile("blind_manifest.json", {
      listening_pack_id: packId,
      signals: [{ signal: "di", dry_file: "dry.wav", candidates: [] }],
    }),
    jsonFile("answer_key.json", { listening_pack_id: keyId, signals: { di: {} } }),
    { webkitRelativePath: "pack/dry.wav", arrayBuffer: async () => new ArrayBuffer(1) },
  ];
  elements.packFolderInput.change({ target: { files } });
  await new Promise(resolve => setImmediate(resolve));
  assert.match(elements.statusLine.textContent, /^Loaded di/);
  await elements.btnRevealKey.click();
  assert.match(elements.statusLine.textContent, expected ? /identities revealed/ : /does not match/);
}

(async () => {
  for (const id of [undefined, null, "", "   ", 42]) await reveal(id, id, false);
  await reveal("pack-a", "pack-b", false);
  await reveal("pack-a", "pack-a", true);
})().catch(err => { console.error(err); process.exitCode = 1; });
