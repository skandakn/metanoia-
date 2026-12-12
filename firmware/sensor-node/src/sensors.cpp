#include "sensors.h"

#include <Wire.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Adafruit_SHT4x.h>
#include <math.h>

namespace {

OneWire g_oneWire(PIN_DS18B20);
DallasTemperature g_ds18(&g_oneWire);
DeviceAddress g_dsAddr{};
bool g_dsPresent = false;
bool g_dsBusy = false;
unsigned long g_dsConvStartMs = 0;
unsigned long g_dsConvWaitMs = 750;
constexpr uint8_t kDsResolutionBits = 12;
float g_lastWaterTempC = DEFAULT_WATER_TEMP_C;
bool g_waterTempValid = false;

Adafruit_SHT4x g_sht4;
bool g_sht4Present = false;
float g_lastAirTempC = 25.0f;
float g_lastHumidityPct = 50.0f;

struct AnalogRingBuffer {
    int samples_mv[ADC_MEDIAN_WINDOW] = {0};
    size_t idx = 0;
    size_t count = 0;

    void push(int mv) {
        samples_mv[idx] = mv;
        idx = (idx + 1) % ADC_MEDIAN_WINDOW;
        if (count < ADC_MEDIAN_WINDOW) {
            count++;
        }
    }

    bool primed() const {
        return count >= ADC_MEDIAN_WINDOW;
    }

    int medianMv() const {
        if (count == 0) {
            return 0;
        }
        int tmp[ADC_MEDIAN_WINDOW];
        for (size_t i = 0; i < count; ++i) {
            tmp[i] = samples_mv[i];
        }
        // Simple insertion sort for small fixed window (N=30)
        for (size_t i = 1; i < count; ++i) {
            int key = tmp[i];
            size_t j = i;
            while (j > 0 && tmp[j - 1] > key) {
                tmp[j] = tmp[j - 1];
                --j;
            }
            tmp[j] = key;
        }
        if (count & 1U) {
            return tmp[count / 2];
        }
        return (tmp[count / 2] + tmp[(count / 2) - 1]) / 2;
    }
};

AnalogRingBuffer g_phRing;
AnalogRingBuffer g_tdsRing;
unsigned long g_lastAnalogSampleMs = 0;

void pollDs18b20(unsigned long nowMs) {
    if (!g_dsPresent) {
        return;
    }
    if (!g_dsBusy) {
        g_ds18.requestTemperatures();
        g_dsConvStartMs = nowMs;
        g_dsBusy = true;
        return;
    }
    if ((nowMs - g_dsConvStartMs) >= g_dsConvWaitMs) {
        float c = g_ds18.getTempC(g_dsAddr);
        if (c != DEVICE_DISCONNECTED_C && c > -55.0f && c < 125.0f) {
            g_lastWaterTempC = c;
            g_waterTempValid = true;
        } else {
            g_waterTempValid = false;
        }
        g_dsBusy = false;
    }
}

float convertVoltageToPh(float phVoltageV) {
    float calibratedV = phVoltageV * PH_DIVIDER_CORRECTION;
    float ph = (PH_SLOPE * calibratedV) + PH_OFFSET;
    if (ph < 0.0f) ph = 0.0f;
    if (ph > 14.0f) ph = 14.0f;
    return ph;
}

float convertVoltageToTdsPpm(float tdsVoltageV, float waterTempC) {
    float v = tdsVoltageV * TDS_VREF_FACTOR;
    if (v <= 0.0f) {
        return 0.0f;
    }
    float compCoeff = 1.0f + TDS_TEMP_COEFF * (waterTempC - 25.0f);
    if (compCoeff < 0.1f) {
        compCoeff = 0.1f;
    }
    float compV = v / compCoeff;
    float tds = (133.42f * compV * compV * compV
                 - 255.86f * compV * compV
                 + 857.39f * compV) * 0.5f * TDS_K_VALUE;
    return tds > 0.0f ? tds : 0.0f;
}

}  // namespace

void sensorsInit() {
    // 1. Ambient Temp & Humidity (SHT41 over I2C)
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN, I2C_FREQ_HZ);
    if (g_sht4.begin(&Wire)) {
        g_sht4.setPrecision(SHT4X_HIGH_PRECISION);
        g_sht4.setHeater(SHT4X_NO_HEATER);
        g_sht4Present = true;
        Serial.println("[SENSORS] SHT41 initialized (ambient temp & humidity)");
    } else {
        Serial.println("[SENSORS] WARN: SHT41 not detected on I2C");
    }

    // 2. Waterproof Water Temperature (DS18B20 over OneWire)
    g_ds18.begin();
    g_ds18.setResolution(kDsResolutionBits);
    g_ds18.setWaitForConversion(false);
    g_dsConvWaitMs = DallasTemperature::millisToWaitForConversion(kDsResolutionBits);
    if (g_ds18.getAddress(g_dsAddr, 0)) {
        g_dsPresent = true;
        g_ds18.requestTemperatures();
        g_dsConvStartMs = millis();
        g_dsBusy = true;
        Serial.println("[SENSORS] DS18B20 initialized (water temp)");
    } else {
        Serial.println("[SENSORS] WARN: DS18B20 not detected; using 25.0 C fallback for TDS compensation");
    }

    // 3. Analog channels: pH (SEN0161) and TDS only (NO Turbidity)
    analogReadResolution(12);
    analogSetPinAttenuation(PIN_PH, ADC_11db);
    analogSetPinAttenuation(PIN_TDS, ADC_11db);
    Serial.println("[SENSORS] ADC1 initialized (pH=GPIO2, TDS=GPIO5; Turbidity disabled)");
}

void sensorsPoll() {
    unsigned long now = millis();
    if ((now - g_lastAnalogSampleMs) >= ANALOG_SAMPLE_INTERVAL_MS) {
        g_lastAnalogSampleMs = now;
        g_phRing.push(analogReadMilliVolts(PIN_PH));
        g_tdsRing.push(analogReadMilliVolts(PIN_TDS));
        pollDs18b20(now);
    }
}

bool sensorsReadAll(SensorReading& out) {
    out.analog_primed = g_phRing.primed() && g_tdsRing.primed();
    if (!out.analog_primed) {
        return false;
    }

    // 1. Water temperature (DS18B20)
    out.ds18_valid = g_waterTempValid;
    out.water_temp_c = g_waterTempValid ? g_lastWaterTempC : DEFAULT_WATER_TEMP_C;

    // 2. Ambient temperature & humidity (SHT41)
    if (g_sht4Present) {
        sensors_event_t humidityEvent, tempEvent;
        if (g_sht4.getEvent(&humidityEvent, &tempEvent)) {
            g_lastAirTempC = tempEvent.temperature;
            g_lastHumidityPct = humidityEvent.relative_humidity;
            out.sht41_valid = true;
        } else {
            out.sht41_valid = false;
        }
    } else {
        out.sht41_valid = false;
    }
    out.air_temp_c = g_lastAirTempC;
    out.humidity_pct = g_lastHumidityPct;

    // 3. Analog pH & TDS (median-filtered mV -> V -> engineering units)
    out.ph_voltage_v = g_phRing.medianMv() / 1000.0f;
    out.tds_voltage_v = g_tdsRing.medianMv() / 1000.0f;
    out.ph = convertVoltageToPh(out.ph_voltage_v);
    out.tds_ppm = convertVoltageToTdsPpm(out.tds_voltage_v, out.water_temp_c);

    return true;
}
