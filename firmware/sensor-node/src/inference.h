#pragma once

#include "config.h"

struct InferenceOutput {
    bool current_is_safe;
    float current_confidence;   // 0.0 - 1.0

    const char* voted_status;   // "safe" or "unsafe"
    float voted_confidence;     // 0.0 - 1.0
    uint8_t vote_samples;       // 1..VOTE_WINDOW_SIZE

    uint32_t dsp_ms;
    uint32_t nn_ms;
    bool using_mock_model;
};

// Initialize TinyML classifier and reset rolling majority vote buffer.
void inferenceInit();

// Run 5-feature classification on [ph, tds_ppm, water_temp_c, air_temp_c, humidity_pct]
// and update the rolling majority vote window.
bool inferenceRun(const float features[FEATURE_COUNT], InferenceOutput& out);
