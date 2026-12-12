# Bill of materials and wiring

This list covers the sensor node, LoRa link, MQTT gateway, and Home Assistant host. Confirm voltage, ADC range, pin assignments, and radio frequency against the exact board variants before powering the assembled system.

## Bill of materials

| Part | Qty | Purpose |
| --- | ---: | --- |
| ESP32-S3 development board | 1 | Sensor acquisition and TinyML classification |
| SEN0161 pH sensor interface and probe | 1 | Water pH measurement |
| SEN0244 TDS sensor interface and probe | 1 | Total dissolved solids in ppm |
| DS18B20 waterproof temperature probe | 1 | Water temperature |
| SHT41 breakout | 1 | Ambient temperature and relative humidity |
| RA-02 LoRa module (SX1278) | 2 | One radio at the node and one at the gateway |
| ESP32-WROOM-32 development board | 1 | LoRa-to-MQTT gateway |
| DS18B20 pull-up resistor (typically 4.7 kΩ) | 1 | OneWire data line pull-up, if not present on the probe assembly |
| Compatible power supplies, wiring, and enclosures | as needed | Power and environmental protection |
| MQTT broker and Home Assistant host | 1 each | Local message transport and dashboard |

The pH and TDS interface boards may require analog signal conditioning. Ensure their output voltage never exceeds the ESP32 ADC input limits; follow the board manufacturer's circuit and calibration guidance. Do not assume a sensor board is 3.3 V safe without checking its specifications.

## Node wiring reference

Pin assignments below follow the reference project's ESP32-S3 example and must be checked against the actual board pinout and firmware configuration.

| Node device | ESP32-S3 connection | Notes |
| --- | --- | --- |
| DS18B20 | GPIO7 | OneWire data; add pull-up to 3.3 V if required |
| SHT41 SDA | GPIO6 | I²C data |
| SHT41 SCL | GPIO15 | I²C clock |
| SEN0244 analog output | GPIO5 | ADC input after confirming safe voltage |
| SEN0161 analog output | GPIO2 | ADC input after confirming safe voltage |
| RA-02 SCK | GPIO41 | SPI clock |
| RA-02 MISO | GPIO39 | SPI MISO |
| RA-02 MOSI | GPIO40 | SPI MOSI |
| RA-02 NSS/CS | GPIO10 | SPI chip select |
| RA-02 RESET | GPIO9 | Radio reset |
| RA-02 DIO0 | GPIO8 | Radio interrupt |
| All node modules | 3.3 V and GND | Check each board's power requirements; share ground |

## Gateway wiring reference

| Gateway device | ESP32-WROOM-32 connection | Notes |
| --- | --- | --- |
| RA-02 SCK | GPIO5 | SPI clock |
| RA-02 MISO | GPIO19 | SPI MISO |
| RA-02 MOSI | GPIO27 | SPI MOSI |
| RA-02 NSS/CS | GPIO18 | SPI chip select |
| RA-02 RESET | GPIO14 | Radio reset |
| RA-02 DIO0 | GPIO26 | Radio interrupt |
| All gateway modules | 3.3 V and GND | Verify radio current requirements and common ground |

Use matching LoRa frequency, spreading factor, bandwidth, coding rate, sync word, and packet format at both radios. The gateway publishes a JSON state document to `metanoia/metanoia-node-01/state`, including the received `rssi` value. Home Assistant requires network access to that MQTT broker.
