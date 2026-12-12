# Metanoia

Metanoia is a four-part water monitoring prototype: an ESP32-S3 sensor and TinyML node sends readings over LoRa to an ESP32 MQTT gateway, which feeds Home Assistant.

## System parts

1. Sensor node: pH (SEN0161), TDS (ppm, SEN0244), water temperature (DS18B20), ambient temperature and humidity (SHT41), and TinyML bacteria classification.
2. LoRa link: RA-02 radio link from sensor node to gateway.
3. MQTT gateway: ESP32-WROOM-32 receives LoRa messages and publishes the readings, classification, confidence, and RSSI.
4. Home Assistant: MQTT sensors, unsafe/offline notifications, and a Lovelace dashboard.

The MQTT state topic is `metanoia/metanoia-node-01/state`. See [architecture](docs/architecture.md), [BOM and wiring](docs/bom-and-wiring.md), and [Home Assistant files](home-assistant/).

## Home Assistant setup

1. Install/configure the MQTT integration and connect it to the gateway broker.
2. Copy `home-assistant/mqtt_sensors.yaml` to the Home Assistant configuration directory. Under `mqtt:` in `configuration.yaml`, include it with `sensor: !include mqtt_sensors.yaml`.
3. Include the automation file using `automation: !include automations.yaml`, merging its entries if an automation file already exists.
4. Import `home-assistant/dashboard.yaml` as a YAML dashboard or paste its configuration into the dashboard raw editor.
5. Adjust the unsafe confidence threshold (default 80%) and stale-message timeout (default 180 seconds) for the model's publishing cadence.

The gateway payload must contain `ph`, `tds_ppm`, `water_temp_c`, `air_temp_c`, `humidity_pct`, `bacteria_status`, `confidence`, and `rssi`. Confidence is expressed as a percentage (0–100). Publish at least once every 180 seconds so Home Assistant does not mark the node unavailable.

## Local MQTT and Home Assistant stack

For team smoke testing, start the optional local stack from this directory:

```sh
docker compose -f home-assistant/docker-compose.yml up -d
```

Open Home Assistant at `http://localhost:8123`. The broker is exposed on port 1883 and is configured for anonymous access for local development only. In the MQTT integration, connect to host `mosquitto`, port `1883` when using the compose network. Set up the included sensors and dashboard as above. Do not expose this broker to an untrusted network.

## Team workflow

Keep firmware payload keys and LoRa settings aligned with the contract in `docs/architecture.md`. Keep credentials and local Home Assistant state out of version control.

## Web dashboard & Render deployment

A zero-dependency Node.js dashboard and telemetry API (`server.js` + `public/index.html`) runs on `PORT` (default `3000`):

```sh
npm run start
npm test
```

- `GET /` — Live water quality dashboard (4 active sensors, no turbidity) with built-in safe/unsafe simulator.
- `GET /health` — Health check endpoint returning active sensor feature list.
- `GET /api/telemetry` — Latest reading, rolling history, and unsafe alerts.
- `POST /api/telemetry` — Ingest JSON telemetry matching the gateway contract.

