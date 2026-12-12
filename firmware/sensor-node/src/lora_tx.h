#pragma once

#include "sensors.h"
#include "inference.h"

// Initialize RA-02 LoRa 433 MHz module over SPI.
bool loraTxInit();

// Format the exact JSON contract (without turbidity) into `outJson`
// and return the number of bytes written (0 on error).
size_t loraFormatPayload(const SensorReading& reading,
                         const InferenceOutput& inference,
                         char* outJson,
                         size_t maxLen);

// Transmit a pre-formatted JSON payload over LoRa.
bool loraTxSend(const char* payload, size_t len);
