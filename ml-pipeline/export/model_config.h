#pragma once

#include <cstddef>

namespace metanoia::model {

// Keep this order identical to scripts/common.py and the sensor-node inference call.
inline constexpr std::size_t kFeatureCount = 5;
inline constexpr const char* kFeatureNames[kFeatureCount] = {
    "ph",
    "tds_ppm",
    "water_temp_c",
    "air_temp_c",
    "humidity_pct",
};

inline constexpr std::size_t kClassCount = 2;
inline constexpr const char* kClassNames[kClassCount] = {"safe", "unsafe"};
inline constexpr int kSafeClassIndex = 0;
inline constexpr int kUnsafeClassIndex = 1;
inline constexpr float kUnsafeProbabilityThreshold = 0.5F;

// Normalization is embedded in the exported TFLite graph. Pass raw calibrated
// values in kFeatureNames order; the model's scalar output is P(unsafe).

}  // namespace metanoia::model
