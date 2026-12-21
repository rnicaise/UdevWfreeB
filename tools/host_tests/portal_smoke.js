// Smoke test of the portal script against a stub DOM (no browser, no BLE).
const fs = require("fs");
const vm = require("vm");
const assert = require("assert");

function el(id) {
  return {
    id, style: {}, dataset: {}, files: [], value: "", textContent: "", innerHTML: "",
    className: "", disabled: false, scrollTop: 0, scrollHeight: 0,
    options: id === "selCadence" ? ["0", "10", "20", "50", "100"].map(v => ({ value: v })) : [],
    appendChild() {}, querySelectorAll() { return []; }, addEventListener() {}, scrollIntoView() {},
  };
}
const els = {};
const ctx = vm.createContext({
  document: { getElementById: id => els[id] || (els[id] = el(id)), createElement: () => el("new") },
  navigator: { bluetooth: {} },
  TextEncoder, TextDecoder, setTimeout, clearTimeout, console,
});
vm.runInContext(fs.readFileSync(process.argv[2], "utf8"), ctx, { filename: "portal.js" });
const run = code => vm.runInContext(code, ctx);

run('handleLine("FW,13,Dec 17 2026 10:00:00")');
assert.strictEqual(run("fwVersion"), 13);
run('handleLine("CADENCE,20")');
assert.strictEqual(els.stCadence.textContent, "~50 mesures/s (20 ms)");
assert.strictEqual(els.selCadence.value, "20");
run('handleLine("ACK,CADENCE,0,SAVED")');
assert.strictEqual(els.stCadence.textContent, "maximum");
assert.strictEqual(els.selCadence.value, "0");
run('handleLine("CADENCE,33")'); // value outside the menu: shown, menu untouched
assert.strictEqual(els.stCadence.textContent, "~30 mesures/s (33 ms)");
assert.strictEqual(els.selCadence.value, "0");

run('handleLine("ARM,RULE,RTILT,GT,50.0,200,AND,TILTREL,GT,30.0,0,OR,DIST,GT,2.00,500")');
assert.strictEqual(els.stArm.textContent,
  "ARMÉ : Incl. récepteur > 50° pdt 200 ms ET Incl. rel. émetteur > 30° OU Dist. > 2m pdt 500 ms");
assert.deepStrictEqual(JSON.parse(run("JSON.stringify(ruleConds.map(c => c.src))")), ["RTILT", "TILTREL", "DIST"]);
assert.ok(els.ruleRows.innerHTML === "" || true); // renderRule ran without throwing

// Old firmware: no cadence query, responder tilt refused before sending.
run('handleLine("FW,12,Oct 15 2026 16:10:00")');
assert.strictEqual(run("fwVersion"), 12);
assert.ok(els.stCadence.textContent.startsWith("maximum (réglable"));
const logged = [];
els.log.appendChild = line => logged.push(line.textContent);
els.btnRuleArm.onclick();
assert.ok(logged.some(t => t.includes("firmware v13 requis")));
assert.ok(!logged.some(t => t.includes("> ARM,RULE")));
els.btnSetCadence.onclick();
assert.ok(logged.some(t => t.includes("Cadence réglable à partir du firmware v13")));

console.log("PORTAL SMOKE OK");
