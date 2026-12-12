# Metanoia five-feature ML pipeline

This pipeline uses exactly these model inputs, in this order:

```text
["ph", "tds_ppm", "water_temp_c", "air_temp_c", "humidity_pct"]
```

The target is laboratory-derived `safe` or `unsafe` for Enterococci. No other measurement is a model input. Sensor values must be calibrated into pH and TDS ppm before training; voltage values are not interchangeable with those units.

## Reference dataset and limitations

The upstream repository places collection firmware, datasets, and utilities under [`training/`](https://github.com/burgueishon/TinyML-Water-Bacteria-Classification/tree/main/training). Its [dataset README](https://github.com/burgueishon/TinyML-Water-Bacteria-Classification/tree/main/training/dataset) describes 36 organized time-series recordings from eight labeled water samples, grouped under safe/unsafe directories. The published CSV schema includes `timestamp`, `temp_c`, `amb_temp_c`, `tds_v`, and `ph_v`. Those logs do not include `humidity_pct`, and pH/TDS columns are voltages rather than calibrated units. Therefore they cannot satisfy this pipeline's five-feature contract as-is. Pair humidity readings with the same sample windows, calibrate the pH/TDS channels, and provide the resulting five columns before preparing data. The scripts fail with a specific missing-feature error rather than filling gaps with guessed values.

The reference data has multiple short recordings from each water sample. The baseline uses a group holdout by `sample_id` so recordings from the same water sample cannot appear in both train and test. Metrics are reported at the held-out sample level by averaging window probabilities within each sample. The small number of independently labeled samples limits the reliability of any score.

## Environment

Use Python 3.10 or 3.11, then install dependencies from this directory:

```sh
python -m venv .venv
# Windows PowerShell: .venv\Scripts\Activate.ps1
# macOS/Linux: source .venv/bin/activate
python -m pip install -r requirements.txt
```

## Prepare logs

Place new/reference logs under `data/raw/`. The simplest accepted CSV has one row per reading and columns named `sample_id`, `ph`, `tds_ppm`, `water_temp_c`, `air_temp_c`, `humidity_pct`, and `label`. Labels must be lowercase `safe` or `unsafe`; each time-series file must contain one label. Additional columns are ignored, and any turbidity-named column is dropped before output.

Folder or filename labels are also recognized, including the upstream layout `organized/safe/*.csv` and `organized/unsafe/*.csv`. For unlabelled raw files under sample folders, provide a two-column label manifest:

```csv
sample_id,label
sample_01,safe
sample_05,unsafe
```

Example for already calibrated logs:

```sh
python scripts/prepare_dataset.py \
  --input data/raw \
  --labels-csv data/raw/sample_labels.csv \
  --output-dir data/processed
```

The upstream raw names `temp_c` and `amb_temp_c` map to the corresponding water and air temperature features. Voltage fields `ph_v` and `tds_v` are converted only when you supply calibration polynomials. Coefficients are listed from constant term upward:

```json
{
  "ph_v_to_ph": [7.0, -3.2],
  "tds_v_to_ppm": [0.0, 250.0, 12.0]
}
```

The numbers above are examples only; measure calibration solutions and replace them with coefficients for the actual sensor boards. Humidity must still be present in each row (or joined from timestamp-aligned SHT41 logs) because it is required by the model contract. Then run:

```sh
python scripts/prepare_dataset.py \
  --input data/raw \
  --labels-csv data/raw/sample_labels.csv \
  --calibration-json data/raw/calibration.json \
  --output-dir data/processed
```

The prepared `dataset.csv` has `sample_id`, the five features in contract order, and `label`. Edge Impulse time-series CSVs are also written beneath `data/processed/edge_impulse/{safe,unsafe}/` with `timestamp` followed by the five ordered features. Invalid rows fail the command by default. Use `--drop-invalid` only when discarding those rows is intentional.

## Train and review

```sh
python scripts/train_baseline.py --input data/processed/dataset.csv --output-dir .
```

The script trains a logistic-regression baseline, a small scikit-learn MLP, and a compact Keras model. It writes held-out sample confusion matrices, accuracy, macro F1, unsafe-class precision/recall/F1, a permutation-importance ranking, and leave-one-feature-out ablation scores beneath `reports/`. The all-five-feature score is the no-turbidity baseline. Each ablation omits one of those five inputs; no excluded measurement is ever used for fitting or evaluation. The Keras network embeds its training-set normalization, so firmware supplies calibrated raw features in the specified order.

The split requires at least four independent `sample_id` groups and both labels in train and test. If the existing dataset is too small for this, collect more separately labeled water samples instead of splitting individual rows at random.

## Export for ESP32-S3 / TFLite Micro

After training, export the float-input TFLite model and C++ byte array:

```sh
python scripts/export_tflite.py \
  --model models/bacteria_classifier.keras \
  --output-dir export
```

This writes `export/bacteria_classifier.tflite` and generated `export/bacteria_model_data.h`. The checked-in [`export/model_config.h`](export/model_config.h) defines the exact five input names and order, class indices, and 0.5 unsafe probability threshold. Include both headers in the firmware and pass an input tensor in that order. The model normalizes internally and returns one sigmoid value, `P(unsafe)`; classify as unsafe when the value is at least the threshold. Inspect the converted model's operators and tensor arena size with the TFLite Micro version selected by firmware before deployment.

## Edge Impulse Studio workflow

1. Collect repeated sensor windows from multiple water samples. Each window must contain calibrated pH, TDS ppm, water temperature, air temperature, and humidity in that exact feature order.
2. Pair each set of readings with a lab result from the same sample. Apply the documented local Enterococci threshold consistently and assign only `safe` or `unsafe`; preserve the source result and sample ID in your data record.
3. Run `prepare_dataset.py` to validate measurements and create class-separated time-series CSV files.
4. In Edge Impulse Studio, create a classification project, choose the time-series data acquisition flow, and upload files from each class folder using the matching label. Set the sample frequency based on actual timestamps, not an assumed default.
5. Create a time-series processing block and classifier, then train and review class-specific precision, recall, confusion matrix, and validation split by water sample. Keep windows from a single sample in only one split.
6. Select an int8 or float32 Arduino library export that fits the ESP32-S3 flash and RAM budget. Keep its sensor axes in the same order listed above and verify inference against held-out samples before attaching `bacteria_status` and `confidence` to telemetry.

This is a prototype classification workflow, not a substitute for laboratory testing or public-health guidance.
