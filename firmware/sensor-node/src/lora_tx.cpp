#include "lora_tx.h"

#include <SPI.h>
#include <LoRa.h>
#include <stdio.h>

namespace {
bool g_loraReady = false;
}

bool loraTxInit() {
    SPI.begin(LORA_SCK_PIN, LORA_MISO_PIN, LORA_MOSI_PIN, LORA_SS_PIN);
    LoRa.setPins(LORA_SS_PIN, LORA_RST_PIN, LORA_DIO0_PIN);
    LoRa.setSPIFrequency(8E6);

    bool ok = false;
    for (int attempt = 1; attempt <= 5; ++attempt) {
        if (LoRa.begin(LORA_FREQ_HZ)) {
            ok = true;
            break;
        }
        Serial.print("[LORA] Init attempt ");
        Serial.print(attempt);
        Serial.println(" failed");
        delay(300);
    }

    if (!ok) {
        Serial.println("[LORA] ERROR: RA-02 init failed; continuing in serial-only mode");
        g_loraReady = false;
        return false;
    }

    LoRa.setSignalBandwidth(LORA_BANDWIDTH);
    LoRa.setSpreadingFactor(LORA_SF);
    LoRa.setCodingRate4(LORA_CR);
    LoRa.setSyncWord(LORA_SYNC_WORD);
    LoRa.setTxPower(LORA_TX_POWER);
    LoRa.enableCrc();

    g_loraReady = true;
    Serial.println("[LORA] RA-02 initialized (433 MHz, SF7, BW 250 kHz, CR 4/5, Sync 0x12)");
    return true;
}

size_t loraFormatPayload(const SensorReading& reading,
                         const InferenceOutput& inference,
                         char* outJson,
                         size_t maxLen) {
    if (outJson == nullptr || maxLen == 0) {
        return 0;
    }

    int written = snprintf(
        outJson,
        maxLen,
        "{\"device_id\":\"%s\",\"ph\":%.2f,\"tds_ppm\":%.1f,"
        "\"water_temp_c\":%.1f,\"air_temp_c\":%.1f,\"humidity_pct\":%.1f,"
        "\"bacteria_status\":\"%s\",\"confidence\":%.2f,\"rssi\":0}",
        DEVICE_ID,
        reading.ph,
        reading.tds_ppm,
        reading.water_temp_c,
        reading.air_temp_c,
        reading.humidity_pct,
        inference.voted_status,
        inference.voted_confidence
    );

    if (written <= 0 || static_cast<size_t>(written) >= maxLen) {
        return 0;
    }
    return static_cast<size_t>(written);
}

bool loraTxSend(const char* payload, size_t len) {
    if (!g_loraReady || payload == nullptr || len == 0) {
        return false;
    }

    if (LoRa.beginPacket() != 1) {
        Serial.println("[LORA] ERROR: beginPacket() failed");
        return false;
    }

    LoRa.write(reinterpret_cast<const uint8_t*>(payload), len);
    int txOk = LoRa.endPacket(true);
    if (txOk != 1) {
        Serial.println("[LORA] ERROR: endPacket() failed");
        return false;
    }
    return true;
}
