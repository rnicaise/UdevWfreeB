// Test of the "Mesures en direct" card of the portal script, against a stub DOM
// (no browser, no hardware). Frames are produced the way the firmware does.
const fs = require("fs");
const vm = require("vm");
const assert = require("assert");

const drawn = [];
function el(id) {
  const e = {
    id, style: {}, dataset: {}, files: [], value: "", textContent: "", innerHTML: "",
    className: "", disabled: false, checked: false, scrollTop: 0, scrollHeight: 0, options: [],
    appendChild() {}, querySelectorAll() { return []; }, addEventListener() {}, scrollIntoView() {},
  };
  if (/Canvas$/.test(id)) {
    e.clientWidth = 600; e.clientHeight = 160; e.width = 0; e.height = 0;
    e.getContext = () => {
      const path = [];
      return new Proxy({}, {
        get: (_, k) => {
          if (k === "moveTo") return (x, y) => path.push(["M", x, y]);
          if (k === "lineTo") return (x, y) => path.push(["L", x, y]);
          if (k === "stroke") return () => { drawn.push({ id, path: path.splice(0) }); };
          if (k === "beginPath") return () => { path.length = 0; };
          return () => {};
        },
        set: () => true,
      });
    };
  }
  return e;
}
const els = {};
const get = id => els[id] || (els[id] = el(id));
const sent = [];
const ctx = vm.createContext({
  document: { getElementById: get, createElement: () => el("new") },
  navigator: { bluetooth: { requestDevice: async () => { throw new Error("unused"); } } },
  confirm: () => true, atob,
  TextEncoder, TextDecoder, setTimeout, clearTimeout, console, Blob, Response,
  DecompressionStream: globalThis.DecompressionStream,
});
vm.runInContext(fs.readFileSync(process.argv[2], "utf8"), ctx, { filename: "portal.js" });
const run = code => vm.runInContext(code, ctx);
const sleep = ms => new Promise(r => setTimeout(r, ms));

function connectBox(role, fw) {
  ctx.__dev = { name: "box", gatt: { disconnect: () => run("onDisconnected()") }, addEventListener() {} };
  ctx.__write = bytes => { sent.push(new TextDecoder().decode(bytes)); return Promise.resolve(); };
  run("device = __dev; rxChar = { writeValue: __write }; setState('connected', 'Connecté')");
  run(`handleLine("ROLE,${role}")`);
  run(`handleLine("FW,${fw},Dec 21 2026 12:31:00")`);
}
// Same layout as stream_encode_frame() in src/v3/main_v3.c.
function frame(seq, v) {
  const b = Buffer.alloc(13);
  b[0] = seq & 0xff;
  v.forEach((x, i) => b.writeInt16LE(x, 1 + 2 * i));
  return "#" + b.toString("base64").replace(/=+$/, "");
}
const feed = line => { ctx.__line = line; run("handleLine(__line)"); };
const status = () => get("imuStatus").textContent;

(async () => {
  // Hidden until a version 3 box is connected.
  assert.strictEqual(get("imuCard").style.display, "none");
  connectBox("INITIATOR", 14);
  await sleep(20); // lets the queued CFG,GET_CADENCE query of the UWB box go out
  assert.strictEqual(get("imuCard").style.display, "none", "UWB box: no live card");
  run("device.gatt.disconnect()");

  // Version 3 box with a firmware that cannot stream yet.
  connectBox("MAITRE", 301);
  assert.strictEqual(get("imuCard").style.display, "");
  assert.ok(get("btnImuStart").disabled);
  assert.ok(/firmware 301/.test(status()) && /302/.test(status()), status());
  run("device.gatt.disconnect()");
  assert.strictEqual(get("imuCard").style.display, "none");

  // Version 3 box, firmware 302.
  connectBox("MAITRE", 302);
  assert.strictEqual(get("btnImuStart").disabled, false);
  assert.ok(get("btnImuStop").disabled);
  assert.strictEqual(status(), "");
  // A frame received before the box confirmed the stream is ignored.
  feed(frame(0, [1, 2, 3, 4, 5, 6]));
  assert.strictEqual(run("imu.received"), 0);

  get("selImuRate").value = "100";
  sent.length = 0;
  get("btnImuStart").onclick();
  await sleep(20);
  assert.deepStrictEqual(sent, ["IMU,START,100\n"]);
  feed("IMU,ON,100,328");
  assert.strictEqual(get("btnImuStop").disabled, false);
  assert.ok(/attente/.test(status()), status());

  // The exact frame produced by the firmware's C encoder (host test):
  // seq 200, -1000 17 1063 mg, gyro -32768 32767 -1.
  const cFrame = fs.readFileSync(process.argv[3], "latin1").trim();
  assert.strictEqual(cFrame, frame(200, [-1000, 17, 1063, -32768, 32767, -1]));
  feed(cFrame);
  let s = run("imu.samples[0]");
  assert.strictEqual(s.t, 0);
  assert.deepStrictEqual(Array.from(s.v.slice(0, 3)), [-1, 0.017, 1.063]);
  assert.ok(Math.abs(s.v[3] + 500) < 1e-9 && Math.abs(s.v[4] - 499.9847) < 1e-3 && Math.abs(s.v[5] + 0.015259) < 1e-5, s.v.join());

  // 3 s at 100 Hz from seq 201 on (wraps past 255 once), with ticks 50..59 lost.
  for (let n = 1; n <= 300; n++) {
    if (n >= 50 && n <= 59) continue;
    feed(frame(200 + n, [0, 0, 1000, 0, 0, 0]));
  }
  assert.strictEqual(run("imu.tick"), 300);
  assert.strictEqual(run("imu.received"), 291);
  const st = run("imuStats()");
  assert.strictEqual(st.expected, 301);
  assert.strictEqual(st.lost, 10);
  assert.ok(Math.abs(st.rate - 100) < 1.5, `rate ${st.rate}`);
  const period = 328 / 32768;
  assert.ok(Math.abs(run("imu.samples[imu.samples.length - 1].t") - 300 * period) < 1e-9);

  drawn.length = 0;
  run("imuDraw()");
  assert.ok(/100 mesures\/s demandées/.test(status()) && /pertes 3,3 % \(10 sur 301\)/.test(status()), status());
  assert.strictEqual(get("imuAz").textContent, "1,00");
  assert.strictEqual(get("imuGx").textContent, "0,0");
  // Each curve is one stroke; the lost stretch breaks it into two segments (2 moveTo).
  const curves = drawn.filter(d => d.id === "imuAccCanvas" && d.path.length > 50);
  assert.strictEqual(curves.length, 3, `${curves.length} curves`);
  for (const c of curves) assert.strictEqual(c.path.filter(p => p[0] === "M").length, 2);
  assert.ok(get("imuAccCanvas").width >= 600);

  // Malformed frames are dropped without breaking the numbering.
  feed("#abc"); feed("#!!!!!!!!!!!!!!!!!!");
  assert.strictEqual(run("imu.received"), 291);

  // Old data leaves the 10 s window.
  for (let n = 301; n <= 1700; n++) feed(frame(200 + n, [0, 0, 1000, 0, 0, 0]));
  assert.ok(run("imu.samples.length") <= 1300, `kept ${run("imu.samples.length")}`);
  assert.ok(run("imu.samples[0].t") >= 1700 * period - 12.1);

  // Stop.
  sent.length = 0;
  get("btnImuStop").onclick();
  await sleep(20);
  assert.deepStrictEqual(sent, ["IMU,STOP\n"]);
  feed("IMU,OFF,1701,1701,1691,0,0");
  assert.ok(get("btnImuStop").disabled);
  assert.ok(/^Arrêté — 1691 mesures reçues/.test(status()), status());
  feed(frame(1, [9, 9, 9, 9, 9, 9]));
  assert.strictEqual(run("imu.received"), 1691, "frames after stop are ignored");

  // Sensor failure reported by the box.
  get("btnImuStart").onclick();
  feed("ERR,IMU_UNAVAILABLE");
  assert.ok(/capteur/.test(status()), status());
  assert.ok(get("btnImuStop").disabled);

  // Disconnect clears everything.
  feed("IMU,ON,50,655");
  feed(frame(0, [0, 0, 1000, 0, 0, 0]));
  // Same number again: 256 periods went by (255 measures lost), not zero.
  feed(frame(0, [0, 0, 1000, 0, 0, 0]));
  assert.strictEqual(run("imu.tick"), 256);
  assert.strictEqual(run("imuStats().lost"), 255);
  run("device.gatt.disconnect()");
  assert.strictEqual(run("imu.running"), false);
  assert.strictEqual(run("imu.samples.length"), 0);
  assert.strictEqual(get("imuCard").style.display, "none");

  await sleep(80);
  console.log("IMU PORTAL OK");
})().catch(e => { console.error(e); process.exit(1); });
