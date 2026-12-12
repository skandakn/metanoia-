#include "config.h"
#include "sensors.h"
#include "inference.h"
#include "lora_tx.h"

namespace {
unsigned long g_lastPublishMs = 0;
bool g_loraReady = false;
char g_payload[LORA_PAYLOAD_MAX_LEN];
}

void setup() {
    Serial.begin(115200);
    unsigned long startWait = millis();
    while (!Serial && (millis() - startWait) < 2000) {
        delay(10);
    }

    Serial.println();
    Serial.println("=== Metanoia Sensor Node (ESP32-S3, No Turbidity) ===");
    Serial.println("Active sensors: pH (SEN0161), TDS, DS18B20, SHT41");
    Serial.println("Feature order: [ph, tds_ppm, water_temp_c, air_temp_c, humidity_pct]");

    sensorsInit();
    inferenceInit();
    g_loraReady = loraTxInit();

    Serial.println("[BOOT] Ready; priming 30-sample ADC median window...");
}

void loop() {
    // Keep non-blocking ADC median buffers and DS18B20 conversion fresh
    sensorsPoll();

    unsigned long now = millis();
    if ((now - g_lastPublishMs) < PUBLISH_INTERVAL_MS) {
        delay(2);
        return;
    }
    g_lastPublishMs = now;

    SensorReading reading{};
    if (!sensorsReadAll(reading)) {
        Serial.println("[LOOP] Waiting for ADC median buffer to prime...");
        return;
    }

    float features[FEATURE_COUNT];
    reading.toFeatureVector(features);

    InferenceOutput result{};
    if (!inferenceRun(features, result)) {
        Serial.println("[LOOP] Inference failed; skipping transmit");
        return;
    }

    size_t len = loraFormatPayload(reading, result, g_payload, sizeof(g_payload));
    if (len == 0) {
        Serial.println("[LOOP] ERROR: Payload formatting failed or truncated");
        return;
    }

    Serial.println(g_payload);
    Serial.print("# Vote ");
    Serial.print(result.vote_samples);
    Serial.print("/");
    Serial.print(VOTE_WINDOW_SIZE);
    Serial.print(" | raw=");
    Serial.print(result.current_is_safe ? "safe" : "unsafe");
    Serial.print(" (");
    Serial.print(result.current_confidence, 2);
    Serial.print(") | voted=");
    Serial.print(result.voted_status);
    Serial.print(" (");
    Serial.print(result.voted_confidence, 2);
    Serial.print(") | mode=");
    Serial.println(result.using_mock_model ? "MOCK" : "EDGE_IMPULSE");

    if (g_loraReady) {
        if (loraTxSend(g_payload, len)) {
            Serial.print("# LoRa TX OK | bytes=");
            Serial.println(len);
        }
    } else {
        Serial.println("# LoRa offline (serial-only mode)");
    }
}
