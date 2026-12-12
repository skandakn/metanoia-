#include "inference.h"

#include <math.h>
#include <string.h>

#if !USE_MOCK_MODEL
#include <enterococci_inferencing.h>
static_assert(
    EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME == FEATURE_COUNT,
    "Edge Impulse model must be trained on 5 features (no turbidity): [ph, tds_ppm, water_temp_c, air_temp_c, humidity_pct]"
);
#endif

namespace {

struct VoteEntry {
    bool is_safe;
    float confidence;
};

VoteEntry g_voteBuffer[VOTE_WINDOW_SIZE] = {};
uint8_t g_voteCount = 0;
uint8_t g_voteIndex = 0;

void updateMajorityVote(bool currentIsSafe, float currentConfidence,
                        const char** votedStatus, float* votedConfidence) {
    g_voteBuffer[g_voteIndex] = {currentIsSafe, currentConfidence};
    g_voteIndex = (g_voteIndex + 1) % VOTE_WINDOW_SIZE;
    if (g_voteCount < VOTE_WINDOW_SIZE) {
        g_voteCount++;
    }

    int safeVotes = 0;
    int unsafeVotes = 0;
    float safeConfSum = 0.0f;
    float unsafeConfSum = 0.0f;

    for (uint8_t i = 0; i < g_voteCount; ++i) {
        if (g_voteBuffer[i].is_safe) {
            safeVotes++;
            safeConfSum += g_voteBuffer[i].confidence;
        } else {
            unsafeVotes++;
            unsafeConfSum += g_voteBuffer[i].confidence;
        }
    }

    if (safeVotes > unsafeVotes) {
        *votedStatus = "safe";
        *votedConfidence = safeConfSum / static_cast<float>(safeVotes);
    } else if (unsafeVotes > safeVotes) {
        *votedStatus = "unsafe";
        *votedConfidence = unsafeConfSum / static_cast<float>(unsafeVotes);
    } else {
        // Tie: fall back to most recent inference
        *votedStatus = currentIsSafe ? "safe" : "unsafe";
        *votedConfidence = currentConfidence;
    }
}

#if USE_MOCK_MODEL
void runMockClassifier(const float features[FEATURE_COUNT],
                       bool& isSafe, float& confidence) {
    // Deterministic heuristic stub using the 5-feature contract:
    // [ph, tds_ppm, water_temp_c, air_temp_c, humidity_pct]
    const float ph = features[FEAT_PH];
    const float tds = features[FEAT_TDS_PPM];
    const float waterTemp = features[FEAT_WATER_TEMP_C];

    float riskScore = 0.0f;

    // pH outside typical coastal/freshwater safe range (6.5 - 8.5)
    if (ph < 6.5f) {
        riskScore += (6.5f - ph) * 0.45f;
    } else if (ph > 8.5f) {
        riskScore += (ph - 8.5f) * 0.45f;
    }

    // Elevated dissolved solids / runoff proxy
    if (tds > 600.0f) {
        riskScore += fminf((tds - 600.0f) / 1000.0f, 0.45f);
    }

    // Warmer water promotes bacterial persistence
    if (waterTemp > 28.0f) {
        riskScore += fminf((waterTemp - 28.0f) * 0.05f, 0.25f);
    }

    isSafe = (riskScore < 0.50f);
    float margin = fabsf(0.50f - riskScore);
    confidence = fminf(0.99f, fmaxf(0.55f, 0.65f + margin * 0.70f));
}
#endif

}  // namespace

void inferenceInit() {
    g_voteCount = 0;
    g_voteIndex = 0;

#if USE_MOCK_MODEL
    Serial.println("[ML] Inference initialized in MOCK MODEL mode (5 features, no turbidity)");
#else
    Serial.println("[ML] Edge Impulse inference initialized");
    Serial.print("[ML] Expected input features: ");
    Serial.println(EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME);
#endif
}

bool inferenceRun(const float features[FEATURE_COUNT], InferenceOutput& out) {
    bool isSafe = true;
    float confidence = 0.0f;
    uint32_t dspMs = 0;
    uint32_t nnMs = 0;

#if USE_MOCK_MODEL
    unsigned long t0 = micros();
    runMockClassifier(features, isSafe, confidence);
    nnMs = static_cast<uint32_t>((micros() - t0) / 1000UL);
    out.using_mock_model = true;
#else
    float buffer[FEATURE_COUNT];
    for (size_t i = 0; i < FEATURE_COUNT; ++i) {
        buffer[i] = features[i];
    }

    signal_t signal;
    int err = numpy::signal_from_buffer(buffer, EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE, &signal);
    if (err != 0) {
        Serial.print("[ML] ERROR: signal_from_buffer failed: ");
        Serial.println(err);
        return false;
    }

    ei_impulse_result_t result = {0};
    err = run_classifier(&signal, &result, false);
    if (err != EI_IMPULSE_OK) {
        Serial.print("[ML] ERROR: run_classifier failed: ");
        Serial.println(err);
        return false;
    }

    float safeScore = 0.0f;
    float unsafeScore = 0.0f;
    for (size_t ix = 0; ix < EI_CLASSIFIER_LABEL_COUNT; ++ix) {
        const char* label = result.classification[ix].label;
        float val = result.classification[ix].value;
        if (strcmp(label, "safe") == 0) {
            safeScore = val;
        } else if (strcmp(label, "unsafe") == 0) {
            unsafeScore = val;
        }
    }

    // Fallback to index 0=safe, 1=unsafe if labels differ
    if (safeScore == 0.0f && unsafeScore == 0.0f && EI_CLASSIFIER_LABEL_COUNT >= 2) {
        safeScore = result.classification[0].value;
        unsafeScore = result.classification[1].value;
    }

    isSafe = (safeScore >= unsafeScore);
    confidence = isSafe ? safeScore : unsafeScore;
    dspMs = result.timing.dsp;
    nnMs = result.timing.classification;
    out.using_mock_model = false;
#endif

    out.current_is_safe = isSafe;
    out.current_confidence = confidence;
    out.dsp_ms = dspMs;
    out.nn_ms = nnMs;

    updateMajorityVote(isSafe, confidence, &out.voted_status, &out.voted_confidence);
    out.vote_samples = g_voteCount;
    return true;
}
