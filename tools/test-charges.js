// Tests the charge splitting: the charges page's splitCharges and typicalLengths, taken from the
// firmware source, and with --cpp the firmware's C++ copy behind /charges.json
// (esp32-camera-stream/ctek_charges.cpp), built with MSVC and checked to agree.
// Usage: node tools/test-charges.js [--cpp] [card-log.jsonl [--clock TIME UPTIME]]
//   card-log.jsonl: a log from http://ctek-esp32:8000/log. --clock: the ESP32's time and uptime
//   when it was taken (from /status), to place the changes made before its clock was set.
const fs = require("fs");
const os = require("os");
const path = require("path");
const assert = require("assert");
const { execFileSync } = require("child_process");

const root = path.join(__dirname, "..");
const ino = fs.readFileSync(path.join(root, "esp32-camera-stream", "esp32-camera-stream.ino"), "utf8");
const js = ino.split("//<charges-js>")[1].split("//</charges-js>")[0];
eval(js + "; global.splitCharges = splitCharges; global.typicalLengths = typicalLengths;");

const args = process.argv.slice(2);
const cpp = args.includes("--cpp");
const ci = args.indexOf("--clock");
const logClock = ci >= 0 ? { time: args[ci + 1], uptime: Number(args[ci + 2]) } : null;
const logFile = args.find((a, i) => a !== "--cpp" && (ci < 0 || i < ci || i > ci + 2));

const hm = t => new Date(t).toISOString().slice(11, 19);
function show(title, charges) {
  console.log("== " + title + ": " + charges.length + " charge(s)");
  for (const c of charges) {
    console.log("  charge, program " + c.mode + ", end " + (c.end == null ? "ongoing" : hm(c.end) + " (" + c.endReason + ", exact " + c.endExact + ")"));
    for (const s of c.stages)
      console.log("    step " + s.step + " " + s.stage.padEnd(12) + (s.exact ? "   " : "by ") + hm(s.start) +
                  "  lasted " + (s.seconds == null ? "ongoing" : s.seconds + " s") + (s.seconds != null ? "  end exact " + s.endExact : ""));
  }
  console.log("  typical: " + JSON.stringify(typicalLengths(charges)));
}

// What /charges.json should say, worked out from the page's splitting: times as seconds since 1970.
function expected(charges, perStep = 10) {
  const lengths = {};
  for (const c of charges)
    for (const s of c.stages)
      if (s.byNext && s.exact && s.endExact) (lengths[s.step] = lengths[s.step] || []).push([s.start / 1000, s.seconds, c.mode]);
  for (const k in lengths) lengths[k] = lengths[k].slice(-perStep);
  const last = charges[charges.length - 1];
  const current = last && last.end == null
    ? { mode: last.mode, stages: last.stages.map(s => [s.step, s.start / 1000, s.exact]) } : null;
  return { charges: charges.length, lengths, current };
}
// /charges.json's reply in the same form.
function fromCpp(j) {
  const lengths = {};
  for (const k in j.lengths) lengths[k] = j.lengths[k].map(([t, sec, mode]) => [Date.parse(t) / 1000, sec, mode]);
  const current = j.current && { mode: j.current.mode, stages: j.current.stages.map(s => [s.step, Date.parse(s.time) / 1000, s.exact]) };
  return { charges: j.charges, lengths, current };
}

let exe = null;
function buildCpp() {
  const vswhere = path.join(process.env["ProgramFiles(x86)"], "Microsoft Visual Studio", "Installer", "vswhere.exe");
  const vs = execFileSync(vswhere, ["-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                                    "-property", "installationPath"]).toString().trim().split(/\r?\n/)[0];
  const vcvars = path.join(vs, "VC", "Auxiliary", "Build", "vcvars64.bat");
  const out = fs.mkdtempSync(path.join(os.tmpdir(), "ctek-charges-"));
  exe = path.join(out, "charges-host-test.exe");
  // _CRT_SECURE_NO_WARNINGS: MSVC alone calls sscanf unsafe; the firmware's compiler doesn't.
  const cmd = `call "${vcvars}" >nul 2>&1 && cl /nologo /EHsc /std:c++17 /W4 /D_CRT_SECURE_NO_WARNINGS ` +
              `/I "${path.join(root, "esp32-camera-stream")}" ` +
              `"${path.join(root, "tools", "charges-host-test.cpp")}" "${path.join(root, "esp32-camera-stream", "ctek_charges.cpp")}" ` +
              `/Fe:"${exe}" /Fo:"${out}\\\\"`;
  fs.writeFileSync(path.join(out, "build.cmd"), "@echo off\r\n" + cmd + "\r\n");
  const log = execFileSync("cmd.exe", ["/c", path.join(out, "build.cmd")], { cwd: out }).toString();
  const warnings = log.split(/\r?\n/).filter(l => /warning|error/i.test(l));
  if (warnings.length) console.log("compiler: " + warnings.join("\n          "));
  console.log("built the C++ copy with MSVC (" + vs + ")");
}
function checkCpp(title, lines, charges, clock) {
  const file = path.join(path.dirname(exe), "log.jsonl");
  fs.writeFileSync(file, lines.map(l => typeof l === "string" ? l : JSON.stringify(l)).join("\n") + "\n");
  const reply = JSON.parse(execFileSync(exe, clock ? [file, clock.time, String(clock.uptime)] : [file]).toString());
  assert.strictEqual(reply.lines, lines.length, title + ": lines read");
  assert.deepStrictEqual(fromCpp(reply), expected(charges), title + ": the C++ copy agrees with the page");
  console.log("  C++ copy agrees: " + JSON.stringify(reply).slice(0, 160) + "...");
  return reply;
}
if (cpp) buildCpp();

// 1. A real log from the card, if given.
if (logFile) {
  const text = fs.readFileSync(logFile, "utf8").split("\n").filter(Boolean);
  const real = text.map(JSON.parse);
  const charges = splitCharges(real, logClock);
  show("real log, " + real.length + " lines" + (logClock ? ", clock " + logClock.time + " at uptime " + logClock.uptime : ""), charges);
  if (cpp) {
    const reply = checkCpp("real log", text, charges, logClock);
    if (reply.current) console.log("  current: " + JSON.stringify(reply.current));
  }
}

// 2. Made up: desk readings, a full charge seen from its start, a restart during Absorption across
// which the step moved on, the power going off, then a charge restarted by a step drop.
let up = 100, seq = 0;
const T = s => "2026-12-13T" + s + "+00:00";
const r = (time, step, power, extra = {}) => ({ seq: ++seq, time: time ? T(time) : "", uptime: up++, valid: true, step,
  stage: ["no step lit", "Desulphation", "Soft start", "Bulk", "Absorption", "Analyse", "Recond", "Float", "Pulse"][step],
  mode: "car+agm", power, error: "off", ...extra });
const made = [
  r("08:00:00", 5, "off"), r("08:00:02", 2, "off"), r("08:00:05", 0, "off"),       // desk: power off
  r("09:00:00", 0, "off"),
  r("09:00:10", 1, "on"), r("09:01:00", 2, "on"), r("09:10:00", 3, "on"), r("09:40:00", 4, "on"),
];
up = 1; made.push(r("", 5, "on"));                     // restart, no clock yet: step moved on while off
made.push(r("11:00:05", 5, "on"));                     // the clock set: the line above was at 11:00:04
made.push(r("11:03:00", 6, "on"), r("11:03:00", 7, "on"));                       // 6 lights with 7
made.push(r("15:00:00", 7, "on", { leds: "flicker" }), r("15:00:01", 7, "on"));
made.push(r("18:00:00", 0, "off"));                                              // charger unplugged
made.push(r("19:00:00", 3, "on"), r("19:30:00", 4, "on"), r("20:00:00", 2, "on"), r("20:05:00", 3, "on"));
const c = splitCharges(made);
show("made-up log", c);
if (cpp) checkCpp("made-up log", made, c);

// The made-up log's expected results.
assert.deepStrictEqual(c.map(x => x.stages.map(s => s.step)), [[1, 2, 3, 4, 5, 7], [3, 4], [2, 3]], "stages (step 6 dropped)");
assert.deepStrictEqual(c[0].stages.map(s => s.exact), [true, true, true, true, false, true], "start seen, except after the restart");
assert.deepStrictEqual(c.map(x => x.endReason), ["power light off", "a new charge began", ""], "how each charge ended");
assert.strictEqual(c[1].stages[0].exact, false, "a charge first seen at step 3 began earlier");
assert.strictEqual(c[2].stages[0].exact, true, "a restart by a step drop is seen");
assert.deepStrictEqual(typicalLengths(c), { 1: [50, 1], 2: [420, 2], 3: [1800, 1] },
                       "typical: exact stages ended by the next stage; even counts averaged");
assert.strictEqual(hm(c[0].stages[4].start), "11:00:04", "a change from before the clock was set, placed by its uptime");

// 2b. Changes logged before the clock was set, as on 20 Dec: the ESP32 and the charger powered on
// together, and the clock was set only after Soft start (uptime 1) and Bulk (uptime 9).
const at = (line, time) => ({ ...line, time });
const powerOn = () => {
  seq = 1400; up = 317032;
  const lines = [at(r("", 0, "off"), "2026-12-16T14:17:19+00:00")];
  seq = 0; up = 1; lines.push(r("", 2, "on"));
  up = 9; lines.push(r("", 3, "on"));
  return lines;
};
const early = powerOn();
assert.deepStrictEqual(splitCharges(early), [], "without a clock, this boot's changes can't be placed");
const clock = { time: "2026-12-20T13:11:39+00:00", uptime: 181 };   // /status: booted 13:08:38
const ce = splitCharges(early, clock);
show("powered on before the clock was set, with /status's clock", ce);
assert.deepStrictEqual(ce[0].stages.map(s => [s.step, new Date(s.start).toISOString(), s.exact]),
                       [[3, "2026-12-20T13:08:47.000Z", true]], "Bulk from its uptime (Soft start lit 8 s before it)");
if (cpp) {
  checkCpp("powered on, clock now", early, ce, clock);
  for (const [time, want] of [["2026-06-20T14:11:39+01:00", "2026-06-20T14:08:47+01:00"],     // summer time
                              ["2026-12-21T00:00:05+00:00", "2026-12-20T23:57:13+00:00"]]) {  // the day before
    const reply = checkCpp("powered on, clock " + time, early, splitCharges(early, { time, uptime: 181 }), { time, uptime: 181 });
    assert.strictEqual(reply.current.stages[0].time, want, "a placed time is written in the clock's zone");
  }
}
// Later, Absorption and Analyse arrive with times: the same boot's earlier changes are placed by them.
const later = [...early];
up = 4000; later.push(at(r("", 4, "on"), "2026-12-20T14:15:18+00:00"));   // 13:08:38 + 4000 s
up = 20000; later.push(at(r("", 5, "on"), "2026-12-20T18:41:58+00:00"));
const cl = splitCharges(later);
show("powered on before the clock was set, placed by a later line", cl);
assert.deepStrictEqual(cl[0].stages.map(s => [s.step, s.exact]), [[3, true], [4, true], [5, true]], "placed changes are exact");
assert.deepStrictEqual(typicalLengths(cl), { 3: [3991, 1], 4: [16000, 1] }, "Bulk's length learned from its uptime");
if (cpp) checkCpp("powered on, placed by a later line", later, cl);
// Two restarts each logged at uptime 1: told apart by seq, so the first's change isn't placed by the
// second's clock.
seq = 0; up = 1;
const twice = [r("", 3, "on")];
seq = 0; up = 1; twice.push(r("", 0, "off"));
up = 30; twice.push(at(r("", 0, "off"), "2026-12-20T13:00:30+00:00"));
assert.deepStrictEqual(splitCharges(twice), [], "a change from an earlier restart is dropped");
if (cpp) checkCpp("two restarts at uptime 1", twice, []);

// 3. With --cpp: a time zone other than UTC (British Summer Time), and the newest 10 per step.
if (cpp) {
  up = 100; seq = 0;
  const bst = [r("", 0, "off")];
  bst[0].time = "2026-06-01T08:59:00+01:00";
  for (let i = 0; i < 12; i++) {
    const a = { ...r("", 1, "on") }, b = { ...r("", 2, "on") }, z = { ...r("", 0, "off") };
    a.time = `2026-06-${String(i + 2).padStart(2, "0")}T09:00:00+01:00`;
    b.time = `2026-06-${String(i + 2).padStart(2, "0")}T09:00:${String(20 + i).padStart(2, "0")}+01:00`;
    z.time = `2026-06-${String(i + 2).padStart(2, "0")}T10:00:00+01:00`;
    bst.push(a, b, z);
  }
  const cb = splitCharges(bst);
  checkCpp("summer time, 12 charges", bst, cb);
  assert.strictEqual(expected(cb).lengths[1].length, 10, "only the newest 10 per step");

  // At most 64 changes wait for a clock (the newest): 70 untimed, alternating steps 3 and 4.
  seq = 0; up = 1;
  const many = [];
  for (let i = 0; i < 70; i++) many.push(r("", 3 + (i % 2), "on"));
  many.push(at(r("", 4, "on"), "2026-12-20T13:00:00+00:00"));
  const cm = splitCharges(many);
  assert.strictEqual(cm.length, 32, "the oldest 6 dropped: 32 charges of steps 3 then 4");
  checkCpp("70 changes before the clock", many, cm);
}
console.log("all checks passed");
