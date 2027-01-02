// MaximumTrainer group-workout relay.
//
// One Durable Object per room passes small JSON messages between riders. Nothing
// about a ride is kept once the room empties: the stored state is only what a
// reconnecting rider needs (roster tokens, the workout, the start time).

const PROTOCOL_VERSION = 1;
const MAX_RIDERS = 20;
const MAX_NAME_LENGTH = 24;
const MAX_WORKOUT_BYTES = 64 * 1024;
const MAX_MESSAGE_BYTES = MAX_WORKOUT_BYTES + 1024;
const MIN_TELEMETRY_INTERVAL_MS = 300;
// Chat anti-flood, per rider (survives reconnects): keep in sync with the app.
const MAX_CHAT_LENGTH = 120;
const MIN_CHAT_INTERVAL_MS = 2000;
const MAX_CHAT_PER_HOUR = 60;
const EMOTES = ["cheer", "bye"];
const MIN_EMOTE_INTERVAL_MS = 9500; // the app waits 10 s
const MAX_EMOTES_PER_HOUR = 20;
const EMPTY_ROOM_TTL_MS = 30 * 60 * 1000;
const MAX_ROOM_AGE_MS = 12 * 60 * 60 * 1000;
// A room nobody rides or talks in is closed (showsActivity()), so a forgotten one cannot eat into
// the free plan's daily messages.
const IDLE_ROOM_MS = 30 * 60 * 1000;
const CODE_ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"; // Crockford base32
const CODE_LENGTH = 4;
const CREATE_ATTEMPTS = 8;

// The daily room: open to everyone, no host and no shared start, on a course that changes each day.
// The day turns at 08:00 UTC, when the fewest people ride on either side of the Atlantic. A ride
// under way then stays in the room it began in, which closes once the last of its riders has left.
const DAY_MS = 24 * 60 * 60 * 1000;
const DAY_TURNS_MS = 8 * 60 * 60 * 1000;
const MAX_DAILY_ROOMS = 10; // one more opens when the day's others are full
const DAILY_COURSES = {
  // Flat and hilly in turn.
  cycling: ["longchamp", "alpe-dhuez", "central-park", "flanders", "milan-sanremo",
            "mont-ventoux", "lake-minnewanka", "mont-royal", "cap-de-formentor"],
  rowing: ["montreal-olympic-basin"],
};

function dailyNumber(now) { return Math.floor((now - DAY_TURNS_MS) / DAY_MS); }

// Round and round in the list's order: every course once before any comes back.
export function dailyCourse(sport, day) {
  const courses = DAILY_COURSES[sport];
  return courses[day % courses.length];
}

// Back into the room you lost the connection to: today's, or yesterday's ride still going.
function parseDailyRoom(raw, today) {
  const match = /^DAILY-(cycling|rowing)-(\d{1,6})-(\d{1,2})$/.exec(raw || "");
  if (!match) return null;
  const day = Number(match[2]);
  const number = Number(match[3]);
  if (day > today || day < today - 1 || number < 1 || number > MAX_DAILY_ROOMS) return null;
  return { sport: match[1], day, number };
}

// Trimmed, single-line, at most MAX_CHAT_LENGTH characters; "" when unusable.
function cleanChatText(raw) {
  if (typeof raw !== "string") return "";
  const flat = raw.replace(/[\u0000-\u001f\u007f\u2028\u2029]+/g, " ").replace(/\s+/g, " ").trim();
  return Array.from(flat).slice(0, MAX_CHAT_LENGTH).join("");
}

// The bundled course's id, or null: rooms of older apps have none.
function cleanCourseId(raw) {
  return typeof raw === "string" && /^[A-Za-z0-9_-]{1,64}$/.test(raw) ? raw : null;
}

// Someone is there: riding, talking or setting the room up. The app's clock
// checks and a paused or finished rider's numbers come without anyone.
function showsActivity(message) {
  return message.type === "tel" ? message.st !== "paused" && message.st !== "done"
                                : ["workout", "start", "chat", "emote"].includes(message.type);
}

function randomCode() {
  const bytes = new Uint8Array(CODE_LENGTH);
  crypto.getRandomValues(bytes);
  return Array.from(bytes, (b) => CODE_ALPHABET[b % CODE_ALPHABET.length]).join("");
}

function normalizeCode(raw) {
  if (!raw) return null;
  const code = raw.toUpperCase().replace(/^GRP-/, "")
    .replace(/O/g, "0").replace(/[IL]/g, "1").replace(/[^0-9A-Z]/g, "");
  if (code.length !== CODE_LENGTH) return null;
  for (const c of code) if (!CODE_ALPHABET.includes(c)) return null;
  return code;
}

function randomToken() {
  const bytes = new Uint8Array(16);
  crypto.getRandomValues(bytes);
  return Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
}

function sanitizeName(raw) {
  const name = (raw || "").replace(/[\u0000-\u001f\u007f]/g, "").trim().slice(0, MAX_NAME_LENGTH);
  return name || "Rider";
}

// The body and looks the others draw you with: short codes of the app's, never shown as text.
function sanitizeLook(raw) {
  return /^[a-z0-9.-]{1,32}$/.test(raw || "") ? raw : undefined;
}

// A country's code: the flag beside the name.
function sanitizeFlag(raw) {
  return /^[a-z]{2}$/.test(raw || "") ? raw : undefined;
}

// Refusals are sent over an accepted socket so clients can read the reason;
// browsers and QWebSocket hide the HTTP status of a failed upgrade.
function refuse(errorCode, extra = {}) {
  const [client, server] = Object.values(new WebSocketPair());
  server.accept();
  server.send(JSON.stringify({ type: "error", code: errorCode, ...extra }));
  server.close(4000, errorCode);
  return new Response(null, { status: 101, webSocket: client });
}

function json(status, body) {
  return new Response(JSON.stringify(body), {
    status,
    headers: { "content-type": "application/json" },
  });
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);

    if (url.pathname === "/health") {
      return json(200, { ok: true, protocol: PROTOCOL_VERSION });
    }

    const today = dailyNumber(Date.now());
    if (url.pathname === "/daily") {
      const sport = url.searchParams.get("sport") === "rowing" ? "rowing" : "cycling";
      let riders = 0;
      for (let number = 1; number <= MAX_DAILY_ROOMS; ++number) {
        const counted = await (await forwardToDailyRoom(env, request, { sport, day: today, number })).json();
        riders += counted.riders;
        if (counted.riders < MAX_RIDERS) break;
      }
      return json(200, { course: dailyCourse(sport, today), riders });
    }

    if (url.pathname !== "/ws") return json(404, { error: "not_found" });
    if (request.headers.get("Upgrade") !== "websocket") {
      return json(426, { error: "websocket_required" });
    }
    if (Number(url.searchParams.get("v")) !== PROTOCOL_VERSION) {
      return refuse("protocol_mismatch", { protocol: PROTOCOL_VERSION });
    }

    if (url.searchParams.get("create") === "1") {
      for (let attempt = 0; attempt < CREATE_ATTEMPTS; ++attempt) {
        const code = randomCode();
        const response = await forwardToRoom(env, request, code, true);
        if (response.status !== 409) return response;
      }
      return refuse("no_free_code");
    }

    if (url.searchParams.has("daily")) {
      const back = url.searchParams.get("token") ? parseDailyRoom(url.searchParams.get("code"), today) : null;
      if (back) return forwardToDailyRoom(env, request, back);
      const sport = url.searchParams.get("daily") === "rowing" ? "rowing" : "cycling";
      for (let number = 1; number <= MAX_DAILY_ROOMS; ++number) {
        const response = await forwardToDailyRoom(env, request, { sport, day: today, number });
        if (response.status !== 409) return response;
      }
      return refuse("room_full", { max: MAX_RIDERS });
    }

    const code = normalizeCode(url.searchParams.get("code"));
    if (!code) return refuse("bad_code");
    return forwardToRoom(env, request, code, false);
  },
};

function forwardToRoom(env, request, code, create) {
  const url = new URL(request.url);
  url.searchParams.set("code", code);
  url.searchParams.set("create", create ? "1" : "0");
  const stub = env.ROOMS.get(env.ROOMS.idFromName(code));
  return stub.fetch(new Request(url.toString(), request));
}

function forwardToDailyRoom(env, request, { sport, day, number }) {
  const url = new URL(request.url);
  const code = `DAILY-${sport}-${day}-${number}`;
  url.searchParams.set("code", code);
  url.searchParams.set("dailyCourse", dailyCourse(sport, day));
  return env.ROOMS.get(env.ROOMS.idFromName(code)).fetch(new Request(url.toString(), request));
}

export class GroupRoom {
  constructor(ctx, env) {
    this.ctx = ctx;
    this.env = env;
    this.loaded = false;
    this.ctx.setWebSocketAutoResponse(
      new WebSocketRequestResponsePair('{"type":"keepalive"}', '{"type":"keepalive"}'));
  }

  async load() {
    if (this.loaded) return;
    const stored = await this.ctx.storage.get(["meta", "riders", "workout"]);
    this.meta = stored.get("meta") || null;
    this.riders = stored.get("riders") || {}; // riderId -> { token, name, joinedAt }
    this.workout = stored.get("workout") || null;
    this.loaded = true;
  }

  async saveMeta() { await this.ctx.storage.put("meta", this.meta); }
  async saveRiders() { await this.ctx.storage.put("riders", this.riders); }

  connectedSockets() {
    return this.ctx.getWebSockets().filter((ws) => ws.deserializeAttachment()?.riderId);
  }

  socketsFor(riderId) {
    return this.connectedSockets().filter((ws) => ws.deserializeAttachment().riderId === riderId);
  }

  connectedRiderIds() {
    return [...new Set(this.connectedSockets().map((ws) => ws.deserializeAttachment().riderId))];
  }

  async fetch(request) {
    await this.load();
    const url = new URL(request.url);
    if (url.pathname === "/daily") return json(200, { riders: this.connectedRiderIds().length });
    const code = url.searchParams.get("code");
    const daily = url.searchParams.has("daily");
    const create = !daily && url.searchParams.get("create") === "1";
    const name = sanitizeName(url.searchParams.get("name"));
    const look = sanitizeLook(url.searchParams.get("look"));
    const flag = sanitizeFlag(url.searchParams.get("flag"));
    const rejoinToken = url.searchParams.get("token") || "";
    const now = Date.now();

    if (this.meta && !this.meta.daily && now - this.meta.createdAt > MAX_ROOM_AGE_MS) {
      await this.wipe();
    }

    if (create) {
      if (this.meta) return json(409, { error: "code_in_use" });
      this.meta = { code, createdAt: now, hostId: null, startAt: null, nextId: 1 };
      this.riders = {};
      this.workout = null;
    } else if (daily && !this.meta) {
      this.meta = { code, createdAt: now, hostId: null, startAt: null, nextId: 1, daily: true };
      this.riders = {};
      this.workout = { name: "Today's ride", xml: "", course: url.searchParams.get("dailyCourse"), together: true };
      await this.ctx.storage.put("workout", this.workout);
    } else if (!this.meta) {
      return refuse("room_not_found");
    }

    let riderId = null;
    for (const [id, rider] of Object.entries(this.riders)) {
      if (rejoinToken && rider.token === rejoinToken) riderId = id;
    }

    let chat = null;
    let emotes = null;
    if (!riderId) {
      if (this.connectedRiderIds().length >= MAX_RIDERS) {
        return daily ? json(409, { error: "room_full" }) : refuse("room_full", { max: MAX_RIDERS });
      }
      riderId = "r" + this.meta.nextId++;
      this.riders[riderId] = { token: randomToken(), name, look, flag, joinedAt: now };
    } else {
      this.riders[riderId].name = name;
      this.riders[riderId].look = look;
      this.riders[riderId].flag = flag;
      for (const old of this.socketsFor(riderId)) {
        // Reconnecting must not reset the chat limits.
        chat = old.deserializeAttachment().chat || chat;
        emotes = old.deserializeAttachment().emotes || emotes;
        old.close(4001, "replaced");
      }
    }

    if (!this.meta.hostId && !this.meta.daily) this.meta.hostId = riderId;
    await this.saveMeta();
    await this.saveRiders();
    await this.ctx.storage.setAlarm(now + this.idleMs());

    const pair = new WebSocketPair();
    const [client, server] = Object.values(pair);
    this.ctx.acceptWebSocket(server);
    server.serializeAttachment({ riderId, ready: false, sensors: {}, lastTelemetryAt: 0, chat, emotes,
                                 lastActiveAt: now, messages: 0 });
    this.reportUse({ rooms: create ? 1 : 0, riders: 1, now: this.ridersNow() });

    this.send(server, {
      type: "welcome",
      protocol: PROTOCOL_VERSION,
      code: this.meta.daily ? this.meta.code : "GRP-" + this.meta.code,
      you: riderId,
      token: this.riders[riderId].token,
      host: this.meta.hostId === riderId,
      serverMs: now,
      maxRiders: MAX_RIDERS,
      startAt: this.meta.startAt,
      workout: this.workout,
    });
    this.broadcastRoster();

    return new Response(null, { status: 101, webSocket: client });
  }

  // Shorter in the smoke test (wrangler dev --var IDLE_ROOM_MS:...).
  idleMs() { return Number(this.env.IDLE_ROOM_MS) || IDLE_ROOM_MS; }

  // Who is here right now, for the dashboard: an id nobody can join with, never the room's code.
  ridersNow() {
    return { room: this.ctx.id.toString(), riders: this.connectedRiderIds().length, at: Date.now() };
  }

  // Totals for the usage dashboard: how much of the free plan the rooms use.
  // Never in the way of a ride: without the usage worker nothing is counted.
  reportUse(totals) {
    if (!this.env.USAGE) return;
    this.ctx.waitUntil((async () => {
      try { await this.env.USAGE.add(totals); } catch (_) { /* not counted */ }
    })());
  }

  roster() {
    const connected = new Map();
    for (const ws of this.connectedSockets()) {
      const att = ws.deserializeAttachment();
      connected.set(att.riderId, att);
    }
    return [...connected.entries()]
      .map(([id, att]) => ({
        id,
        name: this.riders[id]?.name || "Rider",
        look: this.riders[id]?.look,
        flag: this.riders[id]?.flag,
        host: id === this.meta.hostId,
        ready: !!att.ready,
        sensors: att.sensors || {},
        joinedAt: this.riders[id]?.joinedAt || 0,
      }))
      .sort((a, b) => a.joinedAt - b.joinedAt);
  }

  send(ws, message) {
    try { ws.send(JSON.stringify(message)); } catch (_) { /* socket already closing */ }
  }

  broadcast(message, exceptWs = null) {
    const text = JSON.stringify(message);
    for (const ws of this.connectedSockets()) {
      if (ws === exceptWs) continue;
      try { ws.send(text); } catch (_) { /* socket already closing */ }
    }
  }

  broadcastRoster() {
    this.broadcast({ type: "roster", hostId: this.meta.hostId, riders: this.roster() });
  }

  error(ws, code, detail) {
    this.send(ws, { type: "error", code, detail });
  }

  async webSocketMessage(ws, raw) {
    await this.load();
    if (!this.meta) { ws.close(4004, "room_closed"); return; }
    const size = typeof raw === "string" ? raw.length : raw.byteLength;
    if (size > MAX_MESSAGE_BYTES) { this.error(ws, "too_large"); return; }

    let message;
    try { message = JSON.parse(typeof raw === "string" ? raw : new TextDecoder().decode(raw)); }
    catch (_) { this.error(ws, "bad_json"); return; }

    const att = ws.deserializeAttachment();
    if (!att?.riderId) return;
    att.messages = (att.messages || 0) + 1;
    if (showsActivity(message)) att.lastActiveAt = Date.now();
    ws.serializeAttachment(att);
    const isHost = att.riderId === this.meta.hostId;

    switch (message.type) {
      case "ping":
        this.send(ws, { type: "pong", t0: message.t0, serverMs: Date.now() });
        return;

      case "tel": {
        const now = Date.now();
        if (now - att.lastTelemetryAt < MIN_TELEMETRY_INTERVAL_MS) return;
        att.lastTelemetryAt = now;
        ws.serializeAttachment(att);
        const { type, ...fields } = message;
        if (this.meta.daily) delete fields.hr; // not for strangers
        this.broadcast({ ...fields, type: "tel", id: att.riderId }, ws);
        return;
      }

      case "ready":
        att.ready = !!message.ready;
        att.sensors = typeof message.sensors === "object" && message.sensors ? message.sensors : {};
        ws.serializeAttachment(att);
        this.broadcastRoster();
        return;

      case "workout": {
        if (!isHost) { this.error(ws, "host_only"); return; }
        if (this.meta.startAt) { this.error(ws, "already_started"); return; }
        if (typeof message.xml !== "string" || message.xml.length > MAX_WORKOUT_BYTES) {
          this.error(ws, "bad_workout"); return;
        }
        this.workout = {
          name: String(message.name || "").slice(0, 200),
          xml: message.xml,
          course: cleanCourseId(message.course),
          together: message.together !== false,
        };
        await this.ctx.storage.put("workout", this.workout);
        this.broadcast({ type: "workout", ...this.workout });
        return;
      }

      case "start": {
        if (!isHost) { this.error(ws, "host_only"); return; }
        if (!this.workout) { this.error(ws, "no_workout"); return; }
        if (this.meta.startAt) { this.error(ws, "already_started"); return; }
        const now = Date.now();
        const at = Number(message.at);
        if (!Number.isFinite(at) || at < now || at > now + 5 * 60 * 1000) {
          this.error(ws, "bad_start_time"); return;
        }
        this.meta.startAt = at;
        await this.saveMeta();
        this.broadcast({ type: "start", at });
        return;
      }

      case "chat": {
        if (this.meta.daily) { this.error(ws, "chat_off"); return; } // strangers, and nobody to moderate
        const text = cleanChatText(message.text);
        if (!text) { this.error(ws, "bad_chat"); return; }
        const rider = this.riders[att.riderId];
        if (!rider) return;
        const now = Date.now();
        // Counted in the socket attachment (carried over on rejoin, a few
        // bytes against its 2 KB cap), so chat costs no storage writes.
        const chat = att.chat && now - att.chat.windowStart < 60 * 60 * 1000
          ? att.chat : { windowStart: now, count: 0, last: 0 };
        if (now - chat.last < MIN_CHAT_INTERVAL_MS) { this.error(ws, "chat_too_fast"); return; }
        if (chat.count >= MAX_CHAT_PER_HOUR) { this.error(ws, "chat_hourly_limit"); return; }
        chat.count += 1;
        chat.last = now;
        att.chat = chat;
        ws.serializeAttachment(att);
        // Kept in the Worker's logs (3 days) so abuse can be reviewed.
        console.log(JSON.stringify({ event: "chat", room: this.meta.code, rider: att.riderId,
                                     name: rider.name, text }));
        this.broadcast({ type: "chat", id: att.riderId, name: rider.name, text, at: now });
        return;
      }

      // Which of the app's own gestures, never words: allowed in the daily room too.
      case "emote": {
        if (!EMOTES.includes(message.kind)) { this.error(ws, "bad_emote"); return; }
        const rider = this.riders[att.riderId];
        if (!rider) return;
        const now = Date.now();
        const emotes = att.emotes && now - att.emotes.windowStart < 60 * 60 * 1000
          ? att.emotes : { windowStart: now, count: 0, last: att.emotes?.last || 0 };
        if (now - emotes.last < MIN_EMOTE_INTERVAL_MS) { this.error(ws, "emote_too_fast"); return; }
        if (emotes.count >= MAX_EMOTES_PER_HOUR) { this.error(ws, "emote_hourly_limit"); return; }
        emotes.count += 1;
        emotes.last = now;
        att.emotes = emotes;
        ws.serializeAttachment(att);
        const say = Number.isInteger(message.say) && message.say >= 0 && message.say < 100 ? message.say : 0;
        this.broadcast({ type: "emote", id: att.riderId, name: rider.name, kind: message.kind, say });
        return;
      }

      case "leave":
        ws.close(1000, "left");
        await this.onSocketGone(ws, true);
        return;

      default:
        this.error(ws, "unknown_type", message.type);
    }
  }

  async webSocketClose(ws, code, reason) {
    try { ws.close(code === 1005 ? 1000 : code, reason); } catch (_) { /* already closed */ }
    await this.load();
    await this.onSocketGone(ws, code === 1000);
  }

  async webSocketError(ws) {
    await this.load();
    await this.onSocketGone(ws, false);
  }

  async onSocketGone(ws, leftOnPurpose) {
    if (!this.meta) return;
    const att = ws.deserializeAttachment();
    if (!att?.riderId) return;
    ws.serializeAttachment({});
    this.reportUse({ messages: att.messages || 0, now: this.ridersNow() });

    const stillConnected = this.socketsFor(att.riderId).length > 0;
    if (!stillConnected && leftOnPurpose) {
      delete this.riders[att.riderId];
      await this.saveRiders();
    }

    const remaining = this.roster();
    if (!stillConnected && this.meta.hostId === att.riderId && leftOnPurpose) {
      this.meta.hostId = remaining.length ? remaining[0].id : null;
      await this.saveMeta();
    }

    if (remaining.length === 0) {
      await this.ctx.storage.setAlarm(Date.now() + EMPTY_ROOM_TTL_MS);
    } else {
      this.broadcastRoster();
    }
  }

  async alarm() {
    await this.load();
    const sockets = this.connectedSockets();
    if (sockets.length === 0) {
      this.reportUse({ now: this.ridersNow() });
      await this.wipe();
      return;
    }
    const lastActiveAt = Math.max(...sockets.map((ws) => ws.deserializeAttachment().lastActiveAt || 0));
    const quietUntil = lastActiveAt + this.idleMs();
    if (Date.now() < quietUntil) {
      await this.ctx.storage.setAlarm(quietUntil);
      this.reportUse({ now: this.ridersNow() }); // still here: the dashboard forgets rooms it stops hearing of
      return;
    }
    for (const ws of sockets) {
      this.error(ws, "room_idle");
      this.reportUse({ messages: ws.deserializeAttachment().messages || 0 });
      ws.serializeAttachment({});
      ws.close(4005, "room_idle");
    }
    this.reportUse({ now: this.ridersNow() });
    await this.wipe();
  }

  async wipe() {
    await this.ctx.storage.deleteAll();
    this.meta = null;
    this.riders = {};
    this.workout = null;
  }
}
