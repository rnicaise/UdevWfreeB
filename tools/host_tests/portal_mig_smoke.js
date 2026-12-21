// Test of the "Migration vers la version 3" card of the portal script, against
// a stub DOM and a fake Bluetooth layer (no browser, no hardware).
const fs = require("fs");
const path = require("path");
const vm = require("vm");
const assert = require("assert");

function el(id) {
  return {
    id, style: {}, dataset: {}, files: [], value: "", textContent: "", innerHTML: "",
    className: "", disabled: false, checked: false, scrollTop: 0, scrollHeight: 0, options: [],
    appendChild() {}, querySelectorAll() { return []; }, addEventListener() {}, scrollIntoView() {},
  };
}
const els = {};
const get = id => els[id] || (els[id] = el(id));
const logged = [];
const confirms = [];
let confirmAnswer = true;
const bt = { requestDevice: null };
const ctx = vm.createContext({
  document: { getElementById: get, createElement: () => el("new") },
  navigator: { bluetooth: { requestDevice: (...a) => bt.requestDevice(...a) } },
  confirm: msg => { confirms.push(msg); return confirmAnswer; },
  TextEncoder, TextDecoder, setTimeout, clearTimeout, console, Blob, Response,
  DecompressionStream: globalThis.DecompressionStream,
});
vm.runInContext(fs.readFileSync(process.argv[2], "utf8"), ctx, { filename: "portal.js" });
const run = code => vm.runInContext(code, ctx);
get("log").appendChild = line => logged.push(line.textContent.replace(/^\S+\s+/, ""));

const cls = n => get(`migStep${n}`).className;
const state = n => get(`migState${n}`).textContent;
const classes = () => [1, 2, 3, 4, 5, 6, 7].map(cls).join(" ");
const sleep = ms => new Promise(r => setTimeout(r, ms));

// --- fake Bluetooth ---------------------------------------------------------
const sent = [];
let gattConnects = 0;
function fakeDevice(name) {
  const dev = {
    name,
    gatt: {
      connected: false,
      connect: async () => { gattConnects++; return { fake: "server" }; },
      disconnect: () => { if (run("device") === dev) run("onDisconnected()"); },
    },
    addEventListener() {},
  };
  return dev;
}
// What connect() does once the box is found, then the box answers the status queries.
function connectBox(name, role, fw) {
  ctx.__dev = fakeDevice(name);
  ctx.__write = bytes => { sent.push(new TextDecoder().decode(bytes)); return Promise.resolve(); };
  run("device = __dev; rxChar = { writeValue: __write }; setState('connected', 'Connecté')");
  if (role) run(`handleLine("ROLE,${role}")`);
  if (fw) run(`handleLine("FW,${fw},Dec 21 2026 10:00:00")`);
}
const disconnect = () => run("device.gatt.disconnect()");
const uploads = [];
ctx.__upload = async (pkg, server) => { uploads.push({ version: pkg.version, server }); };
run("dfuUpload = __upload");

// --- protobuf helpers for synthetic init packets ----------------------------
const varint = n => { const o = []; do { let b = n % 128; n = Math.floor(n / 128); if (n) b |= 0x80; o.push(b); } while (n); return o; };
const field = (num, wire, payload) => [...varint(num * 8 + wire), ...(wire === 2 ? [...varint(payload.length), ...payload] : payload)];
function initPacket(version, signed = true) {
  const init = [...field(1, 0, varint(version)), ...field(2, 0, varint(52)), ...field(3, 2, varint(0x102)), ...field(4, 0, [0])];
  const command = [...field(1, 0, [1]), ...field(2, 2, init)];
  return new Uint8Array(signed
    ? field(2, 2, [...field(1, 2, command), ...field(2, 0, [0]), ...field(3, 2, new Array(64).fill(7))])
    : field(1, 2, command));
}
function loadPkg(version) {
  ctx.__pkg = { dat: initPacket(version), bin: new Uint8Array(200 * 1024), version };
  run("dfu.pkg = __pkg; $('btnDfuStart').disabled = false; renderMigration()");
}

(async () => {
  // ---- version number read from real, signed packages ----------------------
  const dir = process.argv[3];
  const zips = fs.readdirSync(dir).filter(f => /^((initiator|responder)_gena_ble|version3)_v\d+\.zip$/.test(f));
  assert.ok(zips.length >= 10, `only ${zips.length} packages found`);
  assert.ok(zips.some(f => f.startsWith("version3_")), "no version 3 package found");
  for (const name of zips) {
    const buf = fs.readFileSync(path.join(dir, name));
    ctx.__file = { arrayBuffer: async () => buf.buffer.slice(buf.byteOffset, buf.byteOffset + buf.length) };
    const pkg = await run("parseDfuPackage(__file)");
    assert.strictEqual(pkg.version, +name.match(/_v(\d+)\.zip$/)[1], name);
    assert.ok(pkg.bin.length > 100000 && pkg.dat.length > 100, name);
  }
  // Synthetic init packets: version 3 numbers, unsigned form, damaged data.
  ctx.__d = initPacket(300); assert.strictEqual(run("dfuPackageVersion(__d)"), 300);
  ctx.__d = initPacket(399); assert.strictEqual(run("dfuPackageVersion(__d)"), 399);
  ctx.__d = initPacket(70000); assert.strictEqual(run("dfuPackageVersion(__d)"), 70000);
  ctx.__d = initPacket(301, false); assert.strictEqual(run("dfuPackageVersion(__d)"), 301);
  ctx.__d = initPacket(300).subarray(0, 9); assert.strictEqual(run("dfuPackageVersion(__d)"), 0);
  ctx.__d = new Uint8Array([0xff, 0xff, 0xff]); assert.strictEqual(run("dfuPackageVersion(__d)"), 0);
  ctx.__d = new Uint8Array(0); assert.strictEqual(run("dfuPackageVersion(__d)"), 0);

  // ---- the file inputs: both load the same package --------------------------
  {
    const buf = fs.readFileSync(path.join(dir, "initiator_gena_ble_v14.zip"));
    get("migFile").files = [{ arrayBuffer: async () => buf.buffer.slice(buf.byteOffset, buf.byteOffset + buf.length) }];
    await get("migFile").onchange();
    assert.strictEqual(run("dfu.pkg.version"), 14);
    assert.ok(get("dfuStatus").textContent.startsWith("Package OK — firmware v14, "));
    assert.strictEqual(get("migDfuStatus").textContent, get("dfuStatus").textContent);
    assert.strictEqual(get("btnDfuStart").disabled, false);
    assert.strictEqual(cls(1), "blocked");
    assert.ok(state(1).includes("firmware v14") && state(1).includes("pas une version 3"));
    get("dfuFile").files = [];
    await get("dfuFile").onchange();
    assert.strictEqual(run("dfu.pkg"), null);
    assert.strictEqual(get("btnDfuStart").disabled, true);
  }

  // ---- start: nothing done, nothing enabled ---------------------------------
  assert.strictEqual(classes(), "now todo todo todo todo todo todo");
  assert.ok(get("btnMigOrder").disabled && get("btnMigMaster").disabled && get("btnMigSlave").disabled);
  assert.strictEqual(get("migDone").style.display, "none");

  loadPkg(300);
  assert.strictEqual(classes(), "done now todo todo todo todo todo");
  assert.strictEqual(state(1), "Fichier reconnu : firmware 300.");
  assert.strictEqual(get("btnMigMaster").disabled, false); // a master already in update mode can be picked

  // ---- slave too old to relay the order -------------------------------------
  connectBox("UWB", "INITIATOR", 9);
  assert.strictEqual(cls(2), "blocked");
  assert.ok(state(2).includes("Firmware v9") && state(2).includes("v11"));
  assert.ok(get("btnMigOrder").disabled && get("btnMigMaster").disabled && get("btnMigSlave").disabled);
  disconnect();

  // ---- slave recognised; the order needs the file and both checks ----------
  connectBox("UWB", "INITIATOR", 12);
  assert.strictEqual(classes(), "done done now todo todo todo todo");
  assert.strictEqual(state(2), "Slave reconnu (firmware v12).");
  assert.ok(get("btnMigOrder").disabled);
  assert.ok(state(3).includes("deux vérifications"));
  get("migChkCharge").checked = true; get("migChkCharge").onchange();
  assert.ok(get("btnMigOrder").disabled);
  get("migChkPower").checked = true; get("migChkPower").onchange();
  assert.strictEqual(get("btnMigOrder").disabled, false);
  assert.ok(get("btnMigMaster").disabled, "master update must be impossible while a box is connected");
  assert.ok(get("btnMigSlave").disabled, "slave update must wait for the master");

  // The master button does nothing while connected (it would hit the slave).
  bt.requestDevice = async () => { throw new Error("chooser must not open"); };
  await get("btnMigMaster").onclick();
  assert.strictEqual(sent.filter(s => s.includes("BOOT,DFU")).length, 0);
  // Neither does the slave button before the master is verified.
  await get("btnMigSlave").onclick();
  assert.strictEqual(sent.filter(s => s.includes("BOOT,DFU")).length, 0);

  // ---- order to the master ---------------------------------------------------
  sent.length = 0;
  get("btnMigOrder").onclick();
  await sleep(100);
  assert.deepStrictEqual(sent, ["RESP,DFU\n"]);
  assert.strictEqual(cls(3), "now"); // not acknowledged yet
  run('handleLine("ACK,RESP_DFU_FORWARD_ARMED")');
  assert.strictEqual(cls(3), "done");
  await sleep(900); // automatic disconnection
  assert.strictEqual(run("rxChar"), null);
  assert.strictEqual(classes(), "done done done now todo todo todo");
  assert.ok(state(3).includes("2 minutes"));
  assert.strictEqual(get("btnMigMaster").disabled, false);

  // ---- master update: only a box named TIR_DFU is accepted -------------------
  for (const wrong of ["UWBR_DFU", "UWB", undefined]) {
    bt.requestDevice = async () => fakeDevice(wrong);
    gattConnects = 0;
    await get("btnMigMaster").onclick();
    assert.strictEqual(gattConnects, 0, `must not connect to ${wrong}`);
    assert.strictEqual(uploads.length, 0);
    assert.ok(get("migDfuStatus").textContent.includes("TIR_DFU"));
    assert.strictEqual(cls(4), "now");
    assert.strictEqual(get("btnMigMaster").disabled, false); // can be retried
  }
  let filters = null;
  bt.requestDevice = async opts => { filters = opts; return fakeDevice("TIR_DFU"); };
  await get("btnMigMaster").onclick();
  assert.deepStrictEqual(JSON.parse(JSON.stringify(filters.filters)), [{ services: [0xfe59] }]);
  assert.strictEqual(gattConnects, 1);
  assert.strictEqual(uploads.length, 1);
  assert.strictEqual(uploads[0].version, 300);
  assert.strictEqual(classes(), "done done done done now todo todo");
  assert.ok(state(4).includes("redémarre"));
  assert.strictEqual(sent.filter(s => s.includes("BOOT,DFU")).length, 0);

  // A failed transfer leaves the step undone.
  run("mig.masterUpdated = false; renderMigration()");
  ctx.__fail = async () => { throw new Error("CRC firmware @0"); };
  run("dfuUpload = __fail");
  await get("btnMigMaster").onclick();
  assert.strictEqual(cls(4), "now");
  assert.ok(get("migDfuStatus").textContent.includes("CRC firmware @0"));
  run("dfuUpload = __upload; mig.masterUpdated = true; renderMigration()");
  uploads.length = 0;

  // ---- slave reconnected before the master is verified ------------------------
  connectBox("UWB", "INITIATOR", 12);
  assert.ok(get("btnMigSlave").disabled);
  assert.ok(state(6).includes("étape 5"));
  // The general update button asks before sending version 3 to that slave.
  sent.length = 0; confirms.length = 0; confirmAnswer = false;
  await get("btnDfuStart").onclick();
  assert.strictEqual(confirms.length, 1);
  assert.ok(confirms[0].includes("maître") && confirms[0].includes("sonde"));
  assert.deepStrictEqual(sent, []);
  assert.strictEqual(uploads.length, 0);
  disconnect();

  // Same question when the box is picked already in update mode, except for TIR_DFU.
  confirms.length = 0; gattConnects = 0;
  bt.requestDevice = async () => fakeDevice("UWBR_DFU");
  await get("btnDfuStart").onclick();
  assert.strictEqual(confirms.length, 1);
  assert.strictEqual(gattConnects, 0);
  bt.requestDevice = async () => fakeDevice("TIR_DFU");
  await get("btnDfuStart").onclick();
  assert.strictEqual(confirms.length, 1); // no new question
  assert.strictEqual(uploads.length, 1);
  uploads.length = 0;

  // A package of the UWB range never triggers the question.
  loadPkg(14);
  connectBox("UWB", "INITIATOR", 12);
  confirms.length = 0; sent.length = 0; confirmAnswer = true;
  await get("btnDfuStart").onclick();
  assert.strictEqual(confirms.length, 0);
  assert.deepStrictEqual(sent, ["BOOT,DFU\n"]);
  assert.strictEqual(uploads.length, 1);
  uploads.length = 0;
  disconnect();
  loadPkg(300);

  // ---- master verified ---------------------------------------------------------
  sent.length = 0;
  connectBox("MAITRE 1A2B", "MAITRE", 300);
  assert.strictEqual(run("mig.masterVerified"), true);
  assert.strictEqual(classes(), "done done done done done now todo");
  assert.strictEqual(get("stFw").textContent, "version 3 — firmware 300 (Dec 21 2026 10:00:00)");
  assert.strictEqual(get("stRole").textContent, "MAITRE");
  assert.ok(state(6).includes("Le déconnecter"));
  assert.ok(get("btnMigSlave").disabled && get("btnMigOrder").disabled && get("btnMigMaster").disabled);
  await sleep(50);
  assert.strictEqual(sent.filter(s => s.includes("CADENCE")).length, 0, "no UWB query to a version 3 box");
  disconnect();
  assert.strictEqual(run("mig.masterVerified"), true); // kept after disconnection

  // ---- slave update: no question, through the connected box --------------------
  connectBox("UWB", "INITIATOR", 12);
  assert.strictEqual(get("btnMigSlave").disabled, false);
  sent.length = 0; confirms.length = 0; gattConnects = 0;
  await get("btnMigSlave").onclick();
  assert.strictEqual(confirms.length, 0);
  assert.deepStrictEqual(sent.filter(s => !s.includes("CADENCE")), ["BOOT,DFU\n"]);
  assert.strictEqual(gattConnects, 1);
  assert.strictEqual(uploads.length, 1);
  assert.strictEqual(cls(6), "done");
  assert.ok(state(6).includes("redémarre"));
  disconnect();

  // ---- slave verified: done -----------------------------------------------------
  assert.strictEqual(get("migDone").style.display, "none");
  connectBox("SLAVE 3C4D", "SLAVE", 300);
  assert.strictEqual(classes(), "done done done done done done done");
  assert.strictEqual(get("migDone").style.display, "block");

  // ---- next pair ----------------------------------------------------------------
  get("btnMigReset").onclick();
  assert.strictEqual(run("rxChar"), null);
  assert.strictEqual(run("Object.values(mig).some(Boolean)"), false);
  assert.strictEqual(get("migChkCharge").checked || get("migChkPower").checked || get("migChkMaster").checked, false);
  assert.strictEqual(classes(), "done now todo todo todo todo todo"); // the file stays loaded
  assert.strictEqual(get("migDone").style.display, "none");

  // ---- a slave already in version 3 while its master is not known to be ----------
  connectBox("SLAVE 3C4D", "SLAVE", 300);
  assert.strictEqual(cls(2), "blocked");
  assert.ok(state(2).includes("sans sonde"));
  disconnect();
  run("mig.slaveVerified = false; renderMigration()");

  // ---- page reloaded half-way: the operator states the master is done ------------
  connectBox("UWB", "INITIATOR", 12);
  assert.ok(get("btnMigSlave").disabled);
  get("migChkMaster").checked = true; get("migChkMaster").onchange();
  assert.strictEqual(get("btnMigSlave").disabled, false);
  assert.strictEqual(cls(5), "done");
  disconnect();

  // An old slave no longer blocks once its master is done: it only has to be updated.
  connectBox("UWB", "INITIATOR", 9);
  assert.strictEqual(cls(2), "done");
  assert.strictEqual(get("btnMigSlave").disabled, false);
  assert.ok(get("btnMigOrder").disabled);
  disconnect();

  // ---- identity not read yet: treated as a UWB-range box by the general button ---
  get("migChkMaster").checked = false; get("migChkMaster").onchange();
  connectBox("UWB", null, null);
  assert.strictEqual(state(2), "Lecture du boîtier…");
  assert.ok(get("btnMigOrder").disabled && get("btnMigSlave").disabled);
  confirms.length = 0; confirmAnswer = false; sent.length = 0;
  await get("btnDfuStart").onclick();
  assert.strictEqual(confirms.length, 1);
  assert.deepStrictEqual(sent, []);

  console.log(`MIGRATION PORTAL OK (${zips.length} real packages read)`);
})().catch(e => { console.error(e); process.exit(1); });
