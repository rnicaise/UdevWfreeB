// Test of the "Liaison vélo → veste" card of the portal script, against a stub
// DOM (no browser, no hardware). Lines are the ones sent by firmware 303.
const fs = require("fs");
const vm = require("vm");
const assert = require("assert");

function el(id) {
  return {
    id, style: {}, dataset: {}, value: "", textContent: "", innerHTML: "", className: "",
    disabled: false, checked: false, scrollTop: 0, scrollHeight: 0, children: [],
    appendChild(c) { this.children.push(c); }, append(...c) { this.children.push(...c); },
    replaceChildren(...c) { this.children = c; },
    querySelectorAll() { return []; }, addEventListener() {}, scrollIntoView() {},
  };
}
const els = {};
const get = id => els[id] || (els[id] = el(id));
const sent = [];
const timers = [];
const ctx = vm.createContext({
  document: { getElementById: get, createElement: () => el("new") },
  navigator: { bluetooth: { requestDevice: async () => { throw new Error("unused"); } } },
  confirm: () => true, atob, TextEncoder, TextDecoder, setTimeout, clearTimeout, console,
  setInterval: (fn, ms) => { timers.push(fn); return timers.length; },
  clearInterval: id => { timers[id - 1] = null; },
});
vm.runInContext(fs.readFileSync(process.argv[2], "utf8"), ctx, { filename: "portal.js" });
const run = code => vm.runInContext(code, ctx);
const sleep = ms => new Promise(r => setTimeout(r, ms));
const feed = line => { ctx.__line = line; run("handleLine(__line)"); };
const logged = () => get("log").children.map(c => c.textContent).join("\n");

function connectBox(role, fw) {
  ctx.__dev = { name: "box", gatt: { disconnect: () => run("onDisconnected()") }, addEventListener() {} };
  ctx.__write = bytes => { sent.push(new TextDecoder().decode(bytes)); return Promise.resolve(); };
  run("device = __dev; rxChar = { writeValue: __write }; setState('connected', 'Connecté')");
  feed(`ROLE,${role}`);
  feed(`FW,${fw},Dec 21 2026 14:21:21`);
}

(async () => {
  // Firmware 302 : pas de carte.
  connectBox("MAITRE", 302);
  assert.strictEqual(get("linkCard").style.display, "none", "carte cachée en 302");
  run("onDisconnected()");

  // Veste en 303 : carte, interrogation silencieuse.
  sent.length = 0;
  connectBox("MAITRE", 303);
  await sleep(20);
  assert.strictEqual(get("linkCard").style.display, "", "carte visible en 303");
  assert.ok(sent.join("").includes("ESB,STATUS\n"), "état demandé");
  assert.ok(!logged().includes("> ESB,STATUS"), "demande d'état non affichée dans la console");
  assert.ok(timers.some(Boolean), "interrogation périodique");

  feed("ESB,VESTE,ON,UP,velo=6A1F,rx=1000,perdus=10,evt=0,lat_us=-1,ecart=-3276800,derive_ppm=120,creneaux=900,refus=2,err=0,autres=0");
  assert.match(get("lkState").textContent, /vélo 6A1F reçu/);
  assert.match(get("lkPackets").textContent, /1000 reçus, 10 perdus \(1,0 %\)/);
  assert.match(get("lkClock").textContent, /écart -100,000 s, dérive 120/);
  assert.match(get("lkRadio").textContent, /900 créneaux, 2 refus, 0 erreurs/);
  assert.ok(get("btnLinkTest").disabled, "pas d'essai depuis la veste");
  assert.ok(!logged().includes("ESB,VESTE"), "ligne d'état non affichée dans la console");

  feed("ESB,EVT,TEST,3,7450,TIR_BLOQUE");
  feed("ESB,EVT,CHOC+FREIN,4,-1,TIR_BLOQUE");
  const ev = get("lkEvents").children.map(c => c.textContent);
  assert.match(ev[1], /CHOC\+FREIN n° 4 — délai inconnu/);
  assert.match(ev[3], /TEST n° 3 — reçu 7,5 ms après/);
  assert.ok(logged().includes("ESB,EVT,TEST,3"), "événement affiché dans la console");

  feed("ESB,VESTE,ON,DOWN,velo=6A1F,rx=1000,perdus=10,evt=2,lat_us=7450,ecart=0,derive_ppm=0,creneaux=950,refus=2,err=0,autres=0");
  assert.match(get("lkState").textContent, /en attente du vélo/);

  // Déconnexion : carte cachée, interrogation arrêtée.
  run("onDisconnected()");
  assert.strictEqual(get("linkCard").style.display, "none");
  assert.ok(!timers.some(Boolean), "interrogation arrêtée");

  // Vélo en 303 : bouton d'essai.
  sent.length = 0;
  connectBox("SLAVE", 303);
  feed("ESB,VELO,ON,acq=500,echecs=3,evt=1,file=0,creneaux=800,refus=1,err=0,lect=0");
  assert.match(get("lkPackets").textContent, /500 acquittés par la veste, 3 sans réponse/);
  assert.ok(!get("btnLinkTest").disabled, "essai possible depuis le vélo");
  run('$("btnLinkTest").onclick()');
  await sleep(20);
  assert.ok(sent.join("").includes("ESB,TEST\n"), "essai envoyé");
  feed("ESB,VELO,OFF,acq=500,echecs=3,evt=1,file=0,creneaux=800,refus=1,err=0,lect=0");
  assert.ok(get("btnLinkTest").disabled && !get("btnLinkOn").disabled, "liaison coupée : seul Activer");

  run("onDisconnected()");

  // Firmware 309 : copie des paquets en courbes, événements en traits.
  const frame = (seq, ax) => {
    const b = Buffer.alloc(13);
    b[0] = seq & 0xFF; b.writeInt16LE(ax, 1); b.writeInt16LE(1000, 5);
    return "%" + b.toString("base64").replace(/=+$/, "");
  };
  sent.length = 0;
  connectBox("MAITRE", 308);
  await sleep(20);
  assert.strictEqual(get("lkFlux").style.display, "none", "pas de courbes en 308");
  assert.ok(!sent.join("").includes("ESB,FLUX"), "pas de flux demandé en 308");
  run("onDisconnected()");

  sent.length = 0;
  connectBox("MAITRE", 309);
  await sleep(20);
  assert.strictEqual(get("lkFlux").style.display, "", "courbes visibles en 309");
  assert.ok(sent.join("").includes("ESB,FLUX,ON\n"), "flux demandé");
  assert.ok(!logged().includes("ESB,FLUX"), "demande de flux non affichée");
  feed("ACK,ESB,FLUX,ON");
  assert.ok(!logged().includes("ACK,ESB,FLUX"), "accusé du flux non affiché");
  assert.match(get("lkFluxTitle").textContent, /Reçu du vélo/);
  feed(frame(250, 100));
  feed(frame(251, 200));
  feed("ESB,EVT,CHOC,5,3000,TIR_BLOQUE");
  feed(frame(253, -1500)); // 252 perdu
  feed(frame(254, 50));
  run("linkFluxDraw()");
  assert.strictEqual(run("lkFlux.received"), 4);
  assert.strictEqual(run("lkFlux.tick"), 4, "trou compté");
  assert.strictEqual(run("lkFlux.marks.length"), 1);
  assert.strictEqual(run("lkFlux.marks[0].label"), "CHOC");
  assert.strictEqual(run("lkFlux.marks[0].t"), run("lkFlux.samples[2].t"), "trait sur le paquet qui porte l'événement");
  assert.strictEqual(get("lkAx").textContent, "0,05");
  assert.strictEqual(get("lkAz").textContent, "1,00");
  assert.ok(!logged().includes("%"), "trames non affichées dans la console");
  run("onDisconnected()");
  assert.strictEqual(run("lkFlux.received"), 0, "courbes vidées à la déconnexion");

  sent.length = 0;
  connectBox("SLAVE", 309);
  await sleep(20);
  assert.ok(sent.join("").includes("ESB,FLUX,ON\n"), "flux demandé au vélo");
  assert.match(get("lkFluxTitle").textContent, /Envoyé à la veste/);
  feed(frame(0, 0));
  run("linkFluxDraw()");
  assert.match(get("lkFluxNote").textContent, /partent vers la veste/);

  console.log("LINK PORTAL OK");
})().catch(e => { console.error(e); process.exit(1); });
