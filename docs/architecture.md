# Metanoia system architecture

Metanoia carries sensor readings and an on-device TinyML classification from a water-side node to a Home Assistant dashboard through a LoRa and MQTT gateway.

## Four-part data path

1. **Sensor node** — An ESP32-S3 reads pH (SEN0161), TDS (ppm, SEN0244), water temperature (DS18B20), and ambient temperature and relative humidity (SHT41). The TinyML model produces `bacteria_status` (`safe` or `unsafe`) and `confidence`. The node also records LoRa `rssi` at the receiving gateway.
2. **LoRa link** — The node transmits the readings and classification to the nearby gateway over the configured RA-02 LoRa radio. Keep the payload schema and radio settings aligned at both ends.
3. **MQTT gateway** — An ESP32-WROOM-32 receives the LoRa payload, adds the received signal strength (`rssi`), and publishes one JSON message to `metanoia/metanoia-node-01/state`. It should publish periodically and use MQTT last will/retained availability if a separate availability topic is later adopted. The current Home Assistant configuration detects stale messages after 180 seconds.
4. **Home Assistant** — MQTT sensors extract fields from the JSON state message. The Lovelace view shows the latest readings, classification, confidence, and RSSI. Automations notify on a sufficiently confident unsafe result or when the stream goes stale.

## MQTT payload contract

Publish a JSON object using these exact keys. `confidence` is a percentage from 0 to 100; `rssi` is received signal strength in dBm. Numeric measurements should be JSON numbers.

```json
{
  "ph": 7.12,
  "tds_ppm": 420,
  "water_temp_c": 18.6,
  "air_temp_c": 21.3,
  "humidity_pct": 53.2,
  "bacteria_status": "safe",
  "confidence": 96.4,
  "rssi": -87
}
```

Use `safe` or `unsafe` in lowercase. Configure the node to publish at least once every 180 seconds. A longer interval requires matching changes to each MQTT sensor's `expire_after` and the offline automation description.

## Home Assistant setup

1. Configure the MQTT integration to connect to the gateway broker (or `localhost:1883` when Home Assistant runs on the host and the local compose stack is used).
2. Add the sensor definitions under `mqtt: sensor: !include mqtt_sensors.yaml` in `configuration.yaml`, adjusting the include path for the installation. Include `automations.yaml` using the normal top-level `automation: !include automations.yaml` setting.
3. Import `dashboard.yaml` as a YAML dashboard in Home Assistant, or copy its view into a dashboard's raw configuration editor.
4. Change the confidence threshold in `automations.yaml` as needed. The supplied threshold is 80%.

`home-assistant/automations.yaml` uses the current plural `triggers`, `conditions`, and `actions` automation syntax. If merging into an existing installation, preserve its existing top-level configuration and include directives.
