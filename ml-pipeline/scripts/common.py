"""Shared feature and label contract for the Metanoia ML pipeline."""

FEATURES = ["ph", "tds_ppm", "water_temp_c", "air_temp_c", "humidity_pct"]
LABELS = ["safe", "unsafe"]
LABEL_TO_ID = {label: index for index, label in enumerate(LABELS)}
RANDOM_STATE = 42

