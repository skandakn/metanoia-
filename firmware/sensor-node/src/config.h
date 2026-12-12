#pragma once

#include <Arduino.h>
#include <stddef.h>

// ============================================================================
// Device & Model Configuration
// ============================================================================
#define DEVICE_ID "metanoia-node-01"

// Set to 1 to use the deterministic heuristic stub before Member 2's
// Edge Impulse C++ library is dropped into firmware/sensor-node/lib/.
// Set to 0 once enterococci_inferencing.h (5-feature model) is installed.
#ifndef USE_MOCK_MODEL
#define USE_MOCK_MODEL 1
#endif

// Exact 5-feature contract shared with ml-pipeline and lora-gateway
// Order: [ph, tds_ppm, water_temp_c, air_temp_c, humidity_pct]
// NOTE: Turbidity (SEN0189) is intentionally excluded from this hardware build.
constexpr size_t FEATURE_COUNT = 5;

enum FeatureIndex : size_t {
    FEAT_PH = 0,
    FEAT_TDS_PPM = 1,
    FEAT_WATER_TEMP_C = 2,
    FEAT_AIR_TEMP_C = 3,
    FEAT_HUMIDITY_PCT = 4
};

// ============================================================================
// ESP32-S3 GPIO Pinout (Turbidity GPIO4 intentionally unused/removed)
// ============================================================================
// LoRa RA-02 (SX1276/SX1278 over SPI)
#define LORA_SCK_PIN   41
#define LORA_MISO_PIN  39
#define LORA_MOSI_PIN  40
#define LORA_SS_PIN    10
#define LORA_RST_PIN    9
#define LORA_DIO0_PIN   8

// Water & Ambient Sensors
#define PIN_PH          2    // SEN0161 Analog pH (ADC1_CH1)
#define PIN_TDS         5    // Analog TDS sensor (ADC1_CH4)
#define PIN_DS18B20     7    // DS18B20 OneWire water temperature (4.7k pull-up)
#define I2C_SDA_PIN     6    // SHT41 I2C SDA
#define I2C_SCL_PIN    15    // SHT41 I2C SCL
#define I2C_FREQ_HZ  400000

// ============================================================================
// LoRa 433 MHz Radio Parameters (must match firmware/lora-gateway)
// ============================================================================
constexpr long    LORA_FREQ_HZ    = 433E6;  // 433 MHz
constexpr long    LORA_BANDWIDTH  = 250E3;  // 250 kHz
constexpr int     LORA_SF         = 7;      // Spreading Factor 7
constexpr int     LORA_CR         = 5;      // Coding Rate 4/5
constexpr uint8_t LORA_SYNC_WORD  = 0x12;   // Private network sync word
constexpr int     LORA_TX_POWER   = 17;     // dBm (RA-02 max PA_BOOST ~17-20 dBm)

// ============================================================================
// Sensor Sampling & Calibration Constants
// ============================================================================
constexpr uint32_t ANALOG_SAMPLE_INTERVAL_MS = 40;    // 25 Hz ADC sampling
constexpr uint32_t PUBLISH_INTERVAL_MS       = 1000;  // 1 Hz inference + LoRa TX
constexpr size_t   ADC_MEDIAN_WINDOW         = 30;    // 30-sample median filter

// pH (SEN0161) linear calibration: pH = PH_SLOPE * voltage_v + PH_OFFSET
// NOTE: If using a resistor divider on a 5V SEN0161 output, multiply voltage_v
// via PH_DIVIDER_CORRECTION so ESP32-S3 ADC input never exceeds 3.3V.
constexpr float PH_DIVIDER_CORRECTION = 1.0f;
constexpr float PH_SLOPE              = -5.70f;
constexpr float PH_OFFSET             = 21.34f;

// TDS (SEN0244-compatible) calibration & temperature compensation
constexpr float TDS_VREF_FACTOR       = 1.0f;   // 1.0 when ADC mV is used directly
constexpr float TDS_K_VALUE           = 1.0f;   // Probe calibration multiplier
constexpr float TDS_TEMP_COEFF        = 0.02f;  // 2% per deg C from 25.0 C
constexpr float DEFAULT_WATER_TEMP_C  = 25.0f;  // Fallback if DS18B20 missing

// ============================================================================
// TinyML Rolling Majority Voting Configuration
// ============================================================================
constexpr size_t VOTE_WINDOW_SIZE     = 5;
constexpr size_t LORA_PAYLOAD_MAX_LEN = 240;    // Fits inside SX127x 255-byte FIFO
