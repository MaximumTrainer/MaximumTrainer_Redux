// Smoke test against a running relay:  node test/relay.smoke.mjs [ws://127.0.0.1:8787]
import assert from "node:assert/strict";

const base = process.argv[2] || "ws://127.0.0.1:8787";

class Client {
  constructor(params) {
    const query = new URLSearchParams({ v: "1", ...params });
    this.messages = [];
    this.waiters = [];
    this.ws = new WebSocket(`${base}/ws?${query}`);
    this.ws.onmessage = (event) => {
      const message = JSON.parse(event.data);
      if (process.env.DEBUG) console.log(params.name, event.data.slice(0, 120));
      this.messages.push(message);
      const waiter = this.waiters.find((candidate) => candidate.accepts(message));
      if (!waiter) return;
      this.waiters.splice(this.waiters.indexOf(waiter), 1);
      this.messages.splice(this.messages.indexOf(message), 1);
      waiter.resolve(message);
    };
    this.closed = new Promise((resolve) => (this.ws.onclose = (e) => resolve(e)));
    this.welcome = this.next((m) => m.type === "welcome");
    this.welcome.catch(() => {}); // clients that are refused never get one
  }
  next(accepts, timeoutMs = 3000) {
    const found = this.messages.find(accepts);
    if (found) { this.messages.splice(this.messages.indexOf(found), 1); return Promise.resolve(found); }
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(new Error("timeout waiting for message")), timeoutMs);
      this.waiters.push({ accepts, resolve: (message) => { clearTimeout(timer); resolve(message); } });
    });
  }
  send(message) { this.ws.send(JSON.stringify(message)); }
  close() { this.ws.close(1000); return this.closed; }
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const host = new Client({ create: "1", name: "Host", look: "w42", flag: "ca" });
const hostWelcome = await host.welcome;
assert.equal(hostWelcome.host, true);
assert.match(hostWelcome.code, /^GRP-[0-9A-Z]{4}$/);
const code = hostWelcome.code;
console.log("created", code);

const rider = new Client({ code: code.toLowerCase(), name: "Julie", look: "<b>", flag: "Canada" });
const riderWelcome = await rider.welcome;
assert.equal(riderWelcome.host, false);
const roster = await host.next((m) => m.type === "roster" && m.riders.length === 2);
assert.deepEqual(roster.riders.map((r) => r.name), ["Host", "Julie"]);
assert.deepEqual(roster.riders.map((r) => r.look), ["w42", undefined], "only a look of the app's");
assert.deepEqual(roster.riders.map((r) => r.flag), ["ca", undefined], "only a country's code");

rider.send({ type: "workout", name: "x", xml: "<x/>" });
assert.equal((await rider.next((m) => m.type === "error")).code, "host_only");

host.send({ type: "workout", name: "Over-Unders", xml: "<workout/>", course: "longchamp", together: false });
const shared = await rider.next((m) => m.type === "workout");
assert.equal(shared.name, "Over-Unders");
assert.equal(shared.course, "longchamp");
assert.equal(shared.together, false);
// A free ride: a course, no workout.
host.send({ type: "workout", name: "Longchamp", xml: "", course: "longchamp", together: false });
const free = await rider.next((m) => m.type === "workout");
assert.deepEqual([free.xml, free.course, free.together], ["", "longchamp", false]);
// An older app names no course; a made-up one is dropped.
host.send({ type: "workout", name: "Over-Unders", xml: "<workout/>", course: "../etc" });
const plain = await rider.next((m) => m.type === "workout");
assert.equal(plain.course, null);
assert.equal(plain.together, true);

rider.send({ type: "ready", ready: true, sensors: { power: true } });
const readyRoster = await host.next((m) => m.type === "roster" && m.riders.some((r) => r.ready));
assert.equal(readyRoster.riders.find((r) => r.name === "Julie").ready, true);

rider.send({ type: "ping", t0: 123 });
const pong = await rider.next((m) => m.type === "pong");
assert.equal(pong.t0, 123);
assert.ok(Math.abs(pong.serverMs - Date.now()) < 5000);

const at = Date.now() + 2000;
host.send({ type: "start", at });
assert.equal((await rider.next((m) => m.type === "start")).at, at);

host.send({ type: "tel", t: 1, p: 250, hr: 140, d: 1234.5 });
const tel = await rider.next((m) => m.type === "tel");
assert.equal(tel.id, hostWelcome.you);
assert.equal(tel.p, 250);
assert.equal(tel.d, 1234.5);
assert.equal(host.messages.some((m) => m.type === "tel"), false, "sender must not get its own telemetry");

// Chat: cleaned, echoed to everyone (sender included), and rate limited.
host.send({ type: "chat", text: "  Last one,\nhold on!  " + "x".repeat(200) });
const heard = await rider.next((m) => m.type === "chat");
assert.equal(heard.id, hostWelcome.you);
assert.equal(heard.name, "Host");
assert.ok(heard.text.startsWith("Last one, hold on! "));
assert.equal(Array.from(heard.text).length, 120);
assert.equal((await host.next((m) => m.type === "chat")).text, heard.text);
host.send({ type: "chat", text: "too fast" });
assert.equal((await host.next((m) => m.type === "error")).code, "chat_too_fast");
host.send({ type: "chat", text: "   " });
assert.equal((await host.next((m) => m.type === "error")).code, "bad_chat");

// Emotes: only which one, echoed to everyone, one every 10 s.
rider.send({ type: "emote", kind: "cheer", text: "my own words" });
assert.deepEqual(await host.next((m) => m.type === "emote"), { type: "emote", id: riderWelcome.you, name: "Julie", kind: "cheer" });
assert.equal((await rider.next((m) => m.type === "emote")).kind, "cheer");
rider.send({ type: "emote", kind: "bye" });
assert.equal((await rider.next((m) => m.type === "error")).code, "emote_too_fast");
rider.send({ type: "emote", kind: "insult" });
assert.equal((await rider.next((m) => m.type === "error")).code, "bad_emote");

// Rejoin with the token keeps the id and sees the stored workout and start time.
rider.ws.close(4000);
await rider.closed;
await sleep(200);
const again = new Client({ code, name: "Julie", token: riderWelcome.token });
const againWelcome = await again.welcome;
assert.equal(againWelcome.you, riderWelcome.you);
assert.equal(againWelcome.startAt, at);
assert.equal(againWelcome.workout.name, "Over-Unders");

const missing = new Client({ code: "GRP-ZZZZ", name: "Nobody" });
assert.equal((await missing.next((m) => m.type === "error")).code, "room_not_found");
await missing.closed;

// Fill the room up to the cap: host + again = 2, add 18 more, the 21st is refused.
const extras = [];
for (let i = 0; i < 18; ++i) extras.push(new Client({ code, name: `Sim ${i + 1}` }));
await Promise.all(extras.map((c) => c.welcome));
const overflow = new Client({ code, name: "Late" });
assert.equal((await overflow.next((m) => m.type === "error")).code, "room_full");
await overflow.closed;

// Host leaving hands the room to the next rider.
await host.close();
const handover = await again.next((m) => m.type === "roster" && m.hostId === againWelcome.you);
assert.equal(handover.riders.length, 19);

// Only against a local relay started with a short IDLE_ROOM_MS.
if (process.env.IDLE_ROOM_MS) {
  const forgotten = new Client({ create: "1", name: "Forgetful" });
  const { code: idleCode } = await forgotten.welcome;
  const idle = await forgotten.next((m) => m.type === "error", Number(process.env.IDLE_ROOM_MS) * 3 + 2000);
  assert.equal(idle.code, "room_idle");
  await forgotten.closed;
  const late = new Client({ code: idleCode, name: "Late" });
  assert.equal((await late.next((m) => m.type === "error")).code, "room_not_found");
  await late.closed;
}

// The daily room: no host, no start, no chat, no heart rate, and the same one for everybody.
const http = base.replace(/^ws/, "http");
const before = await (await fetch(`${http}/daily`)).json();
const ada = new Client({ daily: "cycling", name: "Ada" });
const adaWelcome = await ada.welcome;
assert.match(adaWelcome.code, /^DAILY-cycling-\d+-\d+$/);
assert.equal(adaWelcome.host, false);
assert.equal(adaWelcome.startAt, null);
assert.equal(adaWelcome.maxRiders, 50);
assert.deepEqual([adaWelcome.workout.xml, adaWelcome.workout.course, adaWelcome.workout.together], ["", before.course, true]);
const bob = new Client({ daily: "cycling", name: "Bob" });
const bobWelcome = await bob.welcome;
if (bobWelcome.code === adaWelcome.code) {
  ada.send({ type: "tel", t: 1, p: 200, hr: 150, fr: true, aw: 3.1, lead: true });
  const seen = await bob.next((m) => m.type === "tel" && m.id === adaWelcome.you);
  assert.deepEqual([seen.p, seen.hr, seen.fr, seen.aw, seen.lead], [200, undefined, true, 3.1, true]);
}
assert.ok((await (await fetch(`${http}/daily`)).json()).riders >= before.riders + 2);
ada.send({ type: "start", at: Date.now() + 1000 });
assert.equal((await ada.next((m) => m.type === "error")).code, "host_only");
ada.send({ type: "chat", text: "hello" });
assert.equal((await ada.next((m) => m.type === "error")).code, "chat_off");
ada.ws.close(4000);
await ada.closed;
await sleep(200);
const adaAgain = new Client({ daily: "cycling", name: "Ada", code: adaWelcome.code, token: adaWelcome.token });
assert.equal((await adaAgain.welcome).you, adaWelcome.you);
// Full: the next one is taken to another room of the day. Only on a local relay, which has nobody else in it.
if (/127\.0\.0\.1|localhost/.test(base)) {
  const crowd = [];
  for (let i = 0; i < 48; ++i) crowd.push(new Client({ daily: "cycling", name: `Crowd ${i + 1}` }));
  await Promise.all(crowd.map((c) => c.welcome));
  const next = new Client({ daily: "cycling", name: "Next" });
  assert.match((await next.welcome).code, /-2$/);
  assert.equal((await (await fetch(`${http}/daily`)).json()).riders, 51);
  await Promise.all([next, ...crowd].map((c) => c.close()));
}
await Promise.all([adaAgain.close(), bob.close()]);

const badVersion = new Client({ code, name: "Old", v: "0" });
assert.equal((await badVersion.next((m) => m.type === "error")).code, "protocol_mismatch");

await Promise.all([again.close(), ...extras.map((c) => c.close())]);
console.log("relay smoke test passed");
