#pragma once

#include "config.h"

struct SensorReading {
    float ph;
    float tds_ppm;
    float water_temp_c;
    float air_temp_c;
    float humidity_pct;

    // Diagnostics
    float ph_voltage_v;
    float tds_voltage_v;
    bool ds18_valid;
    bool sht41_valid;
    bool analog_primed;

    void toFeatureVector(float out[FEATURE_COUNT]) const {
        out[FEAT_PH] = ph;
        out[FEAT_TDS_PPM] = tds_ppm;
        out[FEAT_WATER_TEMP_C] = water_temp_c;
        out[FEAT_AIR_TEMP_C] = air_temp_c;
        out[FEAT_HUMIDITY_PCT] = humidity_pct;
    }
};

// Initialize I2C (SHT41), OneWire (DS18B20), and ADC1 channels (pH, TDS).
// Turbidity (SEN0189) is excluded.
void sensorsInit();

// Non-blocking periodic ADC + DS18B20 poll; call frequently from loop().
void sensorsPoll();

// Returns true once analog median buffers are filled and a full reading is ready.
bool sensorsReadAll(SensorReading& out);
