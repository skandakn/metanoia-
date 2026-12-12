"use strict";

const assert = require("node:assert/strict");
const { createServer } = require("../server");

async function run() {
  const server = createServer();
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const { port } = server.address();
  const base = `http://127.0.0.1:${port}`;

  try {
    const healthRes = await fetch(`${base}/health`);
    assert.equal(healthRes.status, 200);
    const health = await healthRes.json();
    assert.equal(health.ok, true);
    assert.equal(health.turbidity_sensor, false);
    assert.deepEqual(health.features, [
      "ph",
      "tds_ppm",
      "water_temp_c",
      "air_temp_c",
      "humidity_pct",
    ]);

    const htmlRes = await fetch(`${base}/`);
    assert.equal(htmlRes.status, 200);
    const html = await htmlRes.text();
    assert.match(html, /Metanoia/);

    const postRes = await fetch(`${base}/api/telemetry`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        device_id: "metanoia-node-01",
        ph: 5.9,
        tds_ppm: 840.2,
        water_temp_c: 29.4,
        air_temp_c: 30.1,
        humidity_pct: 71.0,
        bacteria_status: "unsafe",
        confidence: 0.92,
        rssi: -72,
      }),
    });
    assert.equal(postRes.status, 201);
    const created = await postRes.json();
    assert.equal(created.bacteria_status, "unsafe");
    assert.equal(created.confidence, 0.92);

    const badRes = await fetch(`${base}/api/telemetry`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ ph: "bad" }),
    });
    assert.equal(badRes.status, 400);

    const stateRes = await fetch(`${base}/api/telemetry`);
    assert.equal(stateRes.status, 200);
    const state = await stateRes.json();
    assert.equal(state.latest.ph, 5.9);
    assert.ok(state.alerts.length >= 1);

    console.log("All server tests passed.");
  } finally {
    await new Promise((resolve) => server.close(resolve));
  }
}

run().catch((err) => {
  console.error(err);
  process.exit(1);
});
