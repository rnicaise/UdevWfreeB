// Smoke test of the vest card of the portal script against a stub DOM.
const fs = require("fs");
const vm = require("vm");
const assert = require("assert");

function el(id) {
  return {
    id, style: {}, dataset: {}, files: [], value: "", textContent: "", innerHTML: "",
    className: "", disabled: false, scrollTop: 0, scrollHeight: 0, options: [],
    appendChild() {}, querySelectorAll() { return []; }, addEventListener() {}, scrollIntoView() {},
  };
}
const els = {};
const logged = [];
const ctx = vm.createContext({
  document: { getElementById: id => els[id] || (els[id] = el(id)), createElement: () => el("new") },
  navigator: { bluetooth: {} },
  confirm: () => true,
  TextEncoder, TextDecoder, setTimeout, clearTimeout, console,
});
vm.runInContext(fs.readFileSync(process.argv[2], "utf8"), ctx, { filename: "portal.js" });
const run = code => vm.runInContext(code, ctx);
const get = id => ctx.document.getElementById(id);
els.log.appendChild = line => logged.push(line.textContent.replace(/^\S+\s+/, ""));

// Fake NUS write characteristic: collect what the page sends.
const sent = [];
ctx.__write = bytes => { sent.push(new TextDecoder().decode(bytes)); return Promise.resolve(); };
run("rxChar = { writeValue: __write }");
const settle = () => new Promise(r => setTimeout(r, 1100));

(async () => {
  assert.ok(run("connectedButtons.includes('btnVestArm') && connectedButtons.includes('btnVestDisarm')"));

  // Saddle firmware too old: nothing is sent.
  run('handleLine("FW,13,Dec 17 2026 10:00:00")');
  get("selVestRoll").value = "X"; get("selVestForward").value = "Y";
  els.btnVestArm.onclick();
  els.btnVestDisarm.onclick();
  await settle();
  assert.strictEqual(sent.filter(s => s.includes("VEST")).length, 0);
  assert.strictEqual(logged.filter(t => t.includes("firmware v14 requis")).length, 2);

  // v14, axes not chosen: refused.
  run('handleLine("FW,14,Dec 18 2026 14:00:00")');
  get("selVestRoll").value = ""; get("selVestForward").value = "Y";
  els.btnVestArm.onclick();
  get("selVestRoll").value = "X"; get("selVestForward").value = "";
  els.btnVestArm.onclick();
  await settle();
  assert.strictEqual(sent.filter(s => s.includes("VEST")).length, 0);
  assert.strictEqual(logged.filter(t => t.includes("Choisir l'axe")).length, 2);

  // v14, axes chosen: one command, in a single 20-byte write.
  get("selVestRoll").value = "Y"; get("selVestForward").value = "Z";
  els.btnVestArm.onclick();
  await settle();
  assert.deepStrictEqual(sent.filter(s => s.includes("VEST")), ["VEST,ARM,1,Y,Z\n"]);
  assert.ok(logged.some(t => t.endsWith("> VEST,ARM,1,Y,Z")));
  assert.ok(logged.some(t => t.includes("deux bips montants")));

  // The user declines the confirmation: nothing is sent.
  sent.length = 0;
  ctx.confirm = () => false;
  els.btnVestArm.onclick();
  await settle();
  assert.strictEqual(sent.length, 0);
  ctx.confirm = () => true;

  els.btnVestDisarm.onclick();
  await settle();
  assert.deepStrictEqual(sent, ["VEST,DISARM\n"]);

  console.log("VEST PORTAL SMOKE OK");
})().catch(e => { console.error(e); process.exit(1); });
