# Metanoia Sensor Node Firmware (ESP32-S3, No Turbidity)

Modular ESP32-S3 firmware adapted from `burgueishon/TinyML-Water-Bacteria-Classification` for the Metanoia 4-sensor hardware build (**without the SEN0189 turbidity sensor**).

## Active Sensors & 5-Feature Contract

The node samples 4 physical sensors and builds a 5-feature vector in this exact order:

| Index | Feature | Sensor | Interface |
| --- | --- | --- | --- |
| `0` | `ph` | DFRobot SEN0161 | Analog (`ADC1_CH1`) |
| `1` | `tds_ppm` | Analog TDS (temperature-compensated) | Analog (`ADC1_CH4`) |
| `2` | `water_temp_c` | DS18B20 Waterproof | OneWire |
| `3` | `air_temp_c` | SHT41 | I2C |
| `4` | `humidity_pct` | SHT41 | I2C |

> **Hardware Note:** The SEN0189 turbidity sensor (`GPIO4`) from the reference repository is completely removed (no ADC reads, no calibration, no feature slot, and no JSON field).

## ESP32-S3 GPIO Pinout

### Sensors
| Component | Signal | ESP32-S3 GPIO | Notes |
| --- | --- | --- | --- |
| **pH (SEN0161)** | Analog Out | `GPIO2` (`ADC1_CH1`) | Keep output ≤ 3.3V (use resistor divider + `PH_DIVIDER_CORRECTION` if powered at 5V) |
| **TDS Sensor** | Analog Out | `GPIO5` (`ADC1_CH4`) | Powered at 3.3V; compensated using DS18B20 `water_temp_c` |
| **DS18B20** | OneWire `DQ` | `GPIO7` | Requires 4.7 kΩ pull-up to 3.3V |
| **SHT41** | `SDA` | `GPIO6` | I2C @ 400 kHz |
| **SHT41** | `SCL` | `GPIO15` | I2C @ 400 kHz |

### LoRa RA-02 (433 MHz SX1276/SX1278 over SPI)
| RA-02 Pin | ESP32-S3 GPIO |
| --- | --- |
| `SCK` | `GPIO41` |
| `MISO` | `GPIO39` |
| `MOSI` | `GPIO40` |
| `NSS (CS)` | `GPIO10` |
| `RST` | `GPIO9` |
| `DIO0` | `GPIO8` |
| `3.3V` / `GND` | `3.3V` / `GND` |

### LoRa Radio Settings (Must Match `firmware/lora-gateway`)
- **Frequency:** `433 MHz` (`433E6`)
- **Bandwidth:** `250 kHz` (`250E3`)
- **Spreading Factor:** `7`
- **Coding Rate:** `4/5` (`5`)
- **Sync Word:** `0x12`
- **CRC:** Enabled

## LoRa JSON Payload Schema

Transmitted at `1 Hz` after a 30-sample ADC median window primes (~1.2 s after boot), with a 5-inference rolling majority vote:

```json
{"device_id":"metanoia-node-01","ph":7.12,"tds_ppm":340.5,"water_temp_c":24.8,"air_temp_c":27.3,"humidity_pct":62.1,"bacteria_status":"safe","confidence":0.96,"rssi":0}
```

`rssi` is emitted as `0` by the transmitter; the LoRa gateway populates actual `PacketRssi()` upon reception.

## Calibration Constants (`src/config.h`)

- **pH (`SEN0161`):** Linear calibration `pH = PH_SLOPE * (ph_voltage_v * PH_DIVIDER_CORRECTION) + PH_OFFSET`.
  - Default constants: `PH_SLOPE = -5.70f`, `PH_OFFSET = 21.34f`, `PH_DIVIDER_CORRECTION = 1.0f`.
  - Calibrate against pH 4.00 and pH 7.00 buffer solutions before field deployment.
- **TDS:** Uses `TDS_TEMP_COEFF = 0.02f` (2%/°C around 25.0 °C) and `TDS_K_VALUE = 1.0f`.
  - Calibrate `TDS_K_VALUE` using a known conductivity/TDS standard solution (e.g., 1413 µS/cm ≈ 707 ppm).

## Build & Flash (PlatformIO)

```bash
cd firmware/sensor-node
pio run
pio run --target upload
pio device monitor --baud 115200
```

## Enabling the Trained Edge Impulse Model

By default, `src/config.h` sets `#define USE_MOCK_MODEL 1` so the node compiles and runs with a deterministic heuristic stub while Member 2 trains the 5-feature model.

To switch to the real TinyML model:
1. Export the **Arduino library** ZIP from Edge Impulse Studio (trained strictly on `[ph, tds_ppm, water_temp_c, air_temp_c, humidity_pct]`).
2. Extract the `enterococci_inferencing/` folder into `firmware/sensor-node/lib/enterococci_inferencing/`.
3. Set `#define USE_MOCK_MODEL 0` in `src/config.h`.
4. Rebuild and flash with `pio run --target upload`.
   A compile-time `static_assert` verifies `EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME == 5`.
