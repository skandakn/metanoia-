# Metanoia LoRa-to-MQTT Gateway (`firmware/lora-gateway`)

ESP32-WROOM-32 + RA-02 (SX1278, 433 MHz) gateway firmware that receives TinyML water-quality telemetry over LoRa, validates the JSON payload, injects the measured `LoRa.packetRssi()`, and publishes state, availability (LWT), and Home Assistant MQTT Auto-Discovery messages over Wi-Fi.

> **Hardware note:** The Metanoia build does **not** include the SEN0189 turbidity sensor. This gateway does not expect, parse, or publish any turbidity field.

---

## Features

- **433 MHz LoRa RX** configured to match the Metanoia sensor node (`BW=250 kHz`, `SF=7`, `CR=4/5`, `SyncWord=0x12`, CRC enabled).
- **Strict JSON validation**: verifies required fields (`device_id`, `ph`, `tds_ppm`, `water_temp_c`, `air_temp_c`, `humidity_pct`, `bacteria_status`, `confidence`) and physical bounds; drops and logs malformed or oversized packets.
- **RSSI injection**: attaches `LoRa.packetRssi()` as `rssi` in the published JSON payload.
- **MQTT publishing**:
  - State: `metanoia/<device_id>/state`
  - Availability (LWT): `metanoia/<device_id>/status` (`online` / `offline`, retained)
  - Home Assistant MQTT Auto-Discovery: `homeassistant/sensor/metanoia_<metric>/config` (retained) for the 8 active entities (`ph`, `tds_ppm`, `water_temp_c`, `air_temp_c`, `humidity_pct`, `bacteria_status`, `confidence`, `rssi`).
- **Non-blocking Wi-Fi & MQTT auto-reconnect** so LoRa reception continues even during temporary network outages.
- **Hardware Task Watchdog (`esp_task_wdt`)** with a 30-second timeout to recover automatically from bus or stack lockups.

---

## Wiring: RA-02 (SX1278) to ESP32-WROOM-32

Power the RA-02 module strictly from **3.3 V** (never 5 V). Keep antenna connected before powering on.

| RA-02 Pin | ESP32-WROOM-32 Pin | Function |
| --- | --- | --- |
| `VCC` | `3V3` | 3.3 V power supply |
| `GND` | `GND` | Common ground |
| `SCK` | `GPIO 5` | SPI clock |
| `MISO` | `GPIO 19` | SPI MISO |
| `MOSI` | `GPIO 27` | SPI MOSI |
| `NSS` (CS) | `GPIO 18` | SPI chip select |
| `RESET` | `GPIO 14` | Radio reset |
| `DIO0` | `GPIO 26` | RxDone interrupt |

---

## Configuration

1. Copy the template header to create your local configuration (ignored by Git):

   ```sh
   cp config.h.example config.h
   ```

2. Edit `config.h` and set your Wi-Fi and MQTT broker details:
   - `WIFI_SSID` / `WIFI_PASSWORD`
   - `MQTT_HOST` / `MQTT_PORT` (default `1883`)
   - `MQTT_USERNAME` / `MQTT_PASSWORD` (leave empty `""` for anonymous local broker)
   - `DEFAULT_DEVICE_ID` (default `"metanoia-node-01"`)

Never commit `config.h` with real credentials.

---

## Build & Flash

### Option A: Arduino IDE / `arduino-cli`

1. Install the **esp32** board package (Espressif Systems).
2. Install libraries from Library Manager:
   - **LoRa** by Sandeep Mistry (`0.8.0`+)
   - **PubSubClient** by Nick O'Leary (`2.8`+)
   - **ArduinoJson** by Benoit Blanchon (`7.x` or `6.x`)
3. Open `firmware/lora-gateway/lora-gateway.ino`, ensure `config.h` exists in the same folder, select **ESP32 Dev Module**, and upload.
4. Open Serial Monitor at **115200 baud**.

### Option B: PlatformIO

From `firmware/lora-gateway/`:

```sh
pio run -t upload
pio device monitor -b 115200
```

---

## LoRa & MQTT JSON Contract

Incoming LoRa packets must be a JSON object containing the 8 active node fields. The gateway attaches `rssi` from `LoRa.packetRssi()` and publishes:

```json
{"device_id":"metanoia-node-01","ph":7.12,"tds_ppm":340.5,"water_temp_c":24.8,"air_temp_c":27.3,"humidity_pct":62.1,"bacteria_status":"safe","confidence":0.96,"rssi":-68}
```

### Validation Rules

- `device_id`: non-empty string (`[A-Za-z0-9_-]`, max 48 chars).
- `ph`: finite number in `[0.0, 14.0]`.
- `tds_ppm`: finite number in `[0.0, 50000.0]`.
- `water_temp_c`: finite number in `[-55.0, 125.0]`.
- `air_temp_c`: finite number in `[-40.0, 125.0]`.
- `humidity_pct`: finite number in `[0.0, 100.0]`.
- `bacteria_status`: `"safe"` or `"unsafe"` (normalized to lowercase).
- `confidence`: finite number in `[0.0, 100.0]`.
- `rssi`: always populated/overwritten by the gateway using `LoRa.packetRssi()`.

---

## MQTT Topics

| Purpose | Topic | Retain | Payload |
| --- | --- | --- | --- |
| Sensor state | `metanoia/<device_id>/state` | `false` | Validated JSON object with `rssi` |
| Availability (LWT) | `metanoia/<device_id>/status` | `true` | `online` or `offline` |
| HA discovery | `homeassistant/sensor/metanoia_<metric>/config` | `true` | Home Assistant MQTT discovery JSON |

Auto-discovery metrics published: `ph`, `tds_ppm`, `water_temp_c`, `air_temp_c`, `humidity_pct`, `bacteria_status`, `confidence`, and `rssi`.

---

## Testing with `mosquitto_sub`

Replace `<BROKER_HOST>` with your MQTT broker IP or hostname (e.g. `localhost` or `192.168.1.100`). Add `-u <user> -P <pass>` if your broker requires authentication.

Subscribe to all Metanoia state and availability messages:

```sh
mosquitto_sub -h <BROKER_HOST> -p 1883 -t "metanoia/#" -v
```

Subscribe only to node state JSON payloads:

```sh
mosquitto_sub -h <BROKER_HOST> -p 1883 -t "metanoia/metanoia-node-01/state" -v
```

Subscribe only to LWT availability (`online` / `offline`):

```sh
mosquitto_sub -h <BROKER_HOST> -p 1883 -t "metanoia/metanoia-node-01/status" -v
```

Inspect Home Assistant MQTT Auto-Discovery payloads:

```sh
mosquitto_sub -h <BROKER_HOST> -p 1883 -t "homeassistant/sensor/+/config" -v
```
