"use strict";

const http = require("node:http");
const fs = require("node:fs");
const path = require("node:path");

const PORT = Number(process.env.PORT) || 3000;
const HOST = process.env.HOST || "0.0.0.0";
const MAX_HISTORY = 100;
const STALE_AFTER_MS = 180_000;
const PUBLIC_INDEX_PATH = path.join(__dirname, "public", "index.html");

const state = {
  latest: null,
  history: [],
  alerts: [],
};

function classifyHeuristic(reading) {
  let risk = 0;
  if (reading.ph < 6.5) risk += (6.5 - reading.ph) * 0.45;
  else if (reading.ph > 8.5) risk += (reading.ph - 8.5) * 0.45;
  if (reading.tds_ppm > 600) risk += Math.min((reading.tds_ppm - 600) / 1000, 0.45);
  if (reading.water_temp_c > 28) risk += Math.min((reading.water_temp_c - 28) * 0.05, 0.25);

  const status = risk < 0.5 ? "safe" : "unsafe";
  const confidence = Math.min(0.99, Math.max(0.55, 0.65 + Math.abs(0.5 - risk) * 0.7));
  return {
    bacteria_status: status,
    confidence: Number(confidence.toFixed(2)),
  };
}

function normalizeConfidence(raw) {
  if (typeof raw !== "number" || Number.isNaN(raw)) return null;
  const val = raw > 1 ? raw / 100 : raw;
  return Number(Math.min(1, Math.max(0, val)).toFixed(2));
}

function recordTelemetry(payload, source = "device") {
  const required = ["ph", "tds_ppm", "water_temp_c", "air_temp_c", "humidity_pct"];
  for (const key of required) {
    if (typeof payload[key] !== "number" || !Number.isFinite(payload[key])) {
      throw new Error(`Missing or invalid numeric field: ${key}`);
    }
  }

  const fallback = classifyHeuristic(payload);
  const rawStatus = typeof payload.bacteria_status === "string"
    ? payload.bacteria_status.trim().toLowerCase()
    : fallback.bacteria_status;
  const bacteria_status = rawStatus === "safe" || rawStatus === "unsafe"
    ? rawStatus
    : fallback.bacteria_status;

  const normalizedConf = normalizeConfidence(payload.confidence);
  const confidence = normalizedConf !== null ? normalizedConf : fallback.confidence;

  const entry = {
    device_id: typeof payload.device_id === "string" && payload.device_id.trim()
      ? payload.device_id.trim()
      : "metanoia-node-01",
    ph: Number(payload.ph.toFixed(2)),
    tds_ppm: Number(payload.tds_ppm.toFixed(1)),
    water_temp_c: Number(payload.water_temp_c.toFixed(1)),
    air_temp_c: Number(payload.air_temp_c.toFixed(1)),
    humidity_pct: Number(payload.humidity_pct.toFixed(1)),
    bacteria_status,
    confidence,
    rssi: typeof payload.rssi === "number" && Number.isFinite(payload.rssi) ? Math.round(payload.rssi) : -68,
    source,
    received_at: new Date().toISOString(),
  };

  state.latest = entry;
  state.history.push(entry);
  if (state.history.length > MAX_HISTORY) {
    state.history.shift();
  }

  if (entry.bacteria_status === "unsafe" && entry.confidence >= 0.8) {
    state.alerts.unshift({
      device_id: entry.device_id,
      message: `Unsafe bacteria classification (${Math.round(entry.confidence * 100)}% confidence)`,
      ph: entry.ph,
      tds_ppm: entry.tds_ppm,
      water_temp_c: entry.water_temp_c,
      received_at: entry.received_at,
    });
    if (state.alerts.length > 25) state.alerts.pop();
  }

  return entry;
}

// Seed a short baseline series so sparklines and rings render immediately on cold boot
const seedSamples = [
  { ph: 7.08, tds_ppm: 332.0, water_temp_c: 24.4, air_temp_c: 26.8, humidity_pct: 61.0, rssi: -70 },
  { ph: 7.10, tds_ppm: 336.4, water_temp_c: 24.5, air_temp_c: 27.0, humidity_pct: 61.4, rssi: -69 },
  { ph: 7.14, tds_ppm: 338.1, water_temp_c: 24.6, air_temp_c: 27.1, humidity_pct: 61.8, rssi: -68 },
  { ph: 7.11, tds_ppm: 342.0, water_temp_c: 24.7, air_temp_c: 27.2, humidity_pct: 62.0, rssi: -69 },
  { ph: 7.12, tds_ppm: 340.5, water_temp_c: 24.8, air_temp_c: 27.3, humidity_pct: 62.1, rssi: -68 },
];

for (const sample of seedSamples) {
  recordTelemetry(
    {
      device_id: "metanoia-node-01",
      ...sample,
      bacteria_status: "safe",
      confidence: 0.96,
    },
    "seed"
  );
}

function sendJson(res, statusCode, data) {
  const body = JSON.stringify(data);
  res.writeHead(statusCode, {
    "Content-Type": "application/json; charset=utf-8",
    "Cache-Control": "no-store",
  });
  res.end(body);
}

function readJsonBody(req) {
  return new Promise((resolve, reject) => {
    const chunks = [];
    let total = 0;
    req.on("data", (chunk) => {
      total += chunk.length;
      if (total > 64 * 1024) {
        reject(new Error("Payload too large"));
        req.destroy();
        return;
      }
      chunks.push(chunk);
    });
    req.on("end", () => {
      try {
        const raw = Buffer.concat(chunks).toString("utf8").trim();
        resolve(raw ? JSON.parse(raw) : {});
      } catch {
        reject(new Error("Invalid JSON body"));
      }
    });
    req.on("error", reject);
  });
}

function buildSimulatedSample(mode) {
  const unsafe = mode === "unsafe";
  const ph = unsafe ? 5.8 + Math.random() * 0.45 : 6.9 + Math.random() * 0.6;
  const tds_ppm = unsafe ? 780 + Math.random() * 240 : 280 + Math.random() * 140;
  const water_temp_c = unsafe ? 29.0 + Math.random() * 2.5 : 22.5 + Math.random() * 3.0;
  const air_temp_c = 25.0 + Math.random() * 5.0;
  const humidity_pct = 55.0 + Math.random() * 20.0;
  return {
    device_id: "metanoia-node-01",
    ph: Number(ph.toFixed(2)),
    tds_ppm: Number(tds_ppm.toFixed(1)),
    water_temp_c: Number(water_temp_c.toFixed(1)),
    air_temp_c: Number(air_temp_c.toFixed(1)),
    humidity_pct: Number(humidity_pct.toFixed(1)),
    rssi: -Math.round(58 + Math.random() * 22),
  };
}

function createServer() {
  const htmlCache = fs.readFileSync(PUBLIC_INDEX_PATH, "utf8");

  return http.createServer(async (req, res) => {
    const urlPath = (req.url || "/").split("?")[0];

    if (req.method === "GET" && urlPath === "/health") {
      return sendJson(res, 200, {
        ok: true,
        service: "metanoia-dashboard",
        turbidity_sensor: false,
        features: ["ph", "tds_ppm", "water_temp_c", "air_temp_c", "humidity_pct"],
        uptime_s: Math.round(process.uptime()),
      });
    }

    if (req.method === "GET" && urlPath === "/api/telemetry") {
      const lastMs = state.latest ? Date.parse(state.latest.received_at) : 0;
      const online = lastMs > 0 && Date.now() - lastMs <= STALE_AFTER_MS;
      return sendJson(res, 200, {
        online,
        latest: state.latest,
        history: state.history,
        alerts: state.alerts,
      });
    }

    if (req.method === "POST" && urlPath === "/api/telemetry") {
      try {
        const body = await readJsonBody(req);
        const entry = recordTelemetry(body, "api");
        return sendJson(res, 201, entry);
      } catch (err) {
        return sendJson(res, 400, { error: err.message });
      }
    }

    if (req.method === "POST" && urlPath === "/api/simulate") {
      try {
        const body = await readJsonBody(req);
        const mode = body.mode === "unsafe" ? "unsafe" : "safe";
        const entry = recordTelemetry(buildSimulatedSample(mode), "simulator");
        return sendJson(res, 201, entry);
      } catch (err) {
        return sendJson(res, 400, { error: err.message });
      }
    }

    if (req.method === "GET" && (urlPath === "/" || urlPath === "/index.html")) {
      res.writeHead(200, { "Content-Type": "text/html; charset=utf-8" });
      return res.end(htmlCache);
    }

    return sendJson(res, 404, { error: "Not found" });
  });
}

if (require.main === module) {
  const server = createServer();
  server.listen(PORT, HOST, () => {
    console.log(`Metanoia dashboard listening on http://${HOST}:${PORT}`);
  });
}

module.exports = {
  createServer,
  recordTelemetry,
  classifyHeuristic,
};
