#!/usr/bin/env python3
"""Validate and normalize raw logs into model and Edge Impulse inputs.

Feature columns written by this script always follow common.FEATURES. Metadata
and source columns are never passed through as model features.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

import numpy as np
import pandas as pd

from common import FEATURES, LABELS

HEADER_ALIASES = {
    "ph": ("ph", "ph_value"),
    "tds_ppm": ("tds_ppm", "tds"),
    "water_temp_c": ("water_temp_c", "temp_c", "water_temperature_c"),
    "air_temp_c": ("air_temp_c", "amb_temp_c", "ambient_temp_c"),
    "humidity_pct": ("humidity_pct", "humidity", "relative_humidity_pct"),
}
LABEL_COLUMNS = ("label", "class", "bacteria_status", "safety_label")
TURBIDITY_PATTERN = re.compile(r"turb|(^|_)ntu($|_)", re.IGNORECASE)
SAMPLE_PATTERN = re.compile(r"sample[_-]?(\d+)", re.IGNORECASE)


def normalize_header(value: object) -> str:
    text = str(value).strip().lower()
    text = re.sub(r"[^a-z0-9]+", "_", text)
    return text.strip("_")


def discover_csvs(source: Path, output_dir: Path) -> list[Path]:
    if source.is_file():
        if source.suffix.lower() != ".csv":
            raise ValueError(f"Input file is not CSV: {source}")
        return [source]
    if not source.is_dir():
        raise FileNotFoundError(f"Input path does not exist: {source}")
    output_dir = output_dir.resolve()
    return sorted(
        path
        for path in source.rglob("*.csv")
        if output_dir not in path.resolve().parents
    )


def infer_sample_id(path: Path, frame: pd.DataFrame) -> str:
    for column in ("sample_id", "sample", "sample_name"):
        if column in frame.columns and frame[column].notna().any():
            sample_values = frame[column].dropna().astype(str).str.strip().unique()
            if len(sample_values) > 1:
                raise ValueError(f"{path}: one CSV file contains multiple sample IDs in {column}")
            value = sample_values[0]
            if value:
                return value
    match = SAMPLE_PATTERN.search(str(path))
    return f"sample_{int(match.group(1)):02d}" if match else path.stem


def infer_label(path: Path) -> str | None:
    text = str(path).lower()
    if re.search(r"(^|[\\/_.-])unsafe($|[\\/_.-])", text):
        return "unsafe"
    if re.search(r"(^|[\\/_.-])safe($|[\\/_.-])", text):
        return "safe"
    return None


def load_sample_labels(path: Path | None) -> dict[str, str]:
    if path is None:
        return {}
    labels_frame = pd.read_csv(path)
    labels_frame.columns = [normalize_header(column) for column in labels_frame.columns]
    if "sample_id" not in labels_frame or "label" not in labels_frame:
        raise ValueError("Labels CSV must contain sample_id,label columns")
    labels_frame["sample_id"] = labels_frame["sample_id"].astype(str).str.strip()
    labels_frame["label"] = labels_frame["label"].astype(str).str.strip().str.lower()
    bad = sorted(set(labels_frame["label"]) - set(LABELS))
    if bad:
        raise ValueError(f"Labels CSV has unsupported labels: {bad}; use safe or unsafe")
    if labels_frame["sample_id"].duplicated().any():
        raise ValueError("Labels CSV has duplicate sample_id entries")
    return dict(zip(labels_frame["sample_id"], labels_frame["label"], strict=True))


def polynomial(values: pd.Series, coefficients: list[float]) -> pd.Series:
    """Evaluate polynomial coefficients in ascending order (constant first)."""
    result = pd.Series(0.0, index=values.index)
    for power, coefficient in enumerate(coefficients):
        result = result + float(coefficient) * values.pow(power)
    return result


def select_source_column(
    columns: list[str], feature: str, column_map: dict[str, str]
) -> str | None:
    requested = column_map.get(feature)
    if requested:
        normalized = normalize_header(requested)
        if normalized not in columns:
            raise ValueError(f"Mapped source column {requested!r} for {feature} is missing")
        return normalized
    for candidate in HEADER_ALIASES[feature]:
        if candidate in columns:
            return candidate
    return None


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--input", required=True, type=Path,
        help="A CSV file or directory tree of raw/reference CSV logs",
    )
    parser.add_argument(
        "--output-dir", type=Path, default=Path("data/processed"),
        help="Destination for dataset.csv, manifest.json, and Edge Impulse CSVs",
    )
    parser.add_argument("--label-column", help="Column containing safe/unsafe labels")
    parser.add_argument(
        "--labels-csv", type=Path,
        help="Optional sample_id,label CSV for raw files without embedded labels",
    )
    parser.add_argument(
        "--column-map", type=Path,
        help="Optional JSON mapping canonical feature names to source column names",
    )
    parser.add_argument(
        "--calibration-json", type=Path,
        help="Optional JSON polynomial coefficients for voltage sensor columns",
    )
    parser.add_argument(
        "--unsafe-threshold", type=float,
        help="Optional lab-count cutoff; values >= cutoff map to unsafe",
    )
    parser.add_argument(
        "--drop-invalid", action="store_true",
        help="Drop rows with missing/non-numeric features or invalid labels (default: fail)",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    try:
        output_dir = args.output_dir.resolve()
        input_files = discover_csvs(args.input.resolve(), output_dir)
        if args.labels_csv:
            label_manifest = args.labels_csv.resolve()
            input_files = [path for path in input_files if path.resolve() != label_manifest]
        if not input_files:
            raise ValueError(f"No CSV files found under {args.input}")

        column_map = {}
        if args.column_map:
            column_map = json.loads(args.column_map.read_text(encoding="utf-8"))
            unknown = sorted(set(column_map) - set(FEATURES))
            if unknown:
                raise ValueError(f"Column map contains unsupported feature keys: {unknown}")

        calibration = {}
        if args.calibration_json:
            calibration = json.loads(args.calibration_json.read_text(encoding="utf-8"))

        labels_by_sample = load_sample_labels(args.labels_csv)
        processed_frames = []
        edge_files = []
        dropped_turbidity_columns = 0
        dropped_rows = 0

        for csv_path in input_files:
            raw = pd.read_csv(csv_path)
            raw.columns = [normalize_header(column) for column in raw.columns]
            if raw.columns.duplicated().any():
                repeated = sorted(set(raw.columns[raw.columns.duplicated()]))
                raise ValueError(f"{csv_path}: duplicate columns after normalization: {repeated}")

            turbidity_columns = [column for column in raw.columns if TURBIDITY_PATTERN.search(column)]
            dropped_turbidity_columns += len(turbidity_columns)
            frame = raw.drop(columns=turbidity_columns)
            sample_id = infer_sample_id(csv_path, frame)

            label_column = normalize_header(args.label_column) if args.label_column else None
            if label_column and label_column not in frame:
                raise ValueError(f"{csv_path}: requested label column {args.label_column!r} is missing")
            if label_column is None:
                label_column = next((column for column in LABEL_COLUMNS if column in frame), None)
            if label_column and label_column in frame:
                raw_labels = frame[label_column]
            else:
                label = labels_by_sample.get(sample_id) or infer_label(csv_path)
                if label is None:
                    raise ValueError(
                        f"{csv_path}: label not found; use safe/unsafe folders or filenames, "
                        "a label column, or --labels-csv"
                    )
                raw_labels = pd.Series(label, index=frame.index)

            normalized_labels = raw_labels.astype(str).str.strip().str.lower()
            if args.unsafe_threshold is not None:
                lab_values = pd.to_numeric(raw_labels, errors="coerce")
                if lab_values.isna().any():
                    raise ValueError(
                        f"{csv_path}: --unsafe-threshold requires a numeric lab-count label column"
                    )
                normalized_labels = np.where(
                    lab_values >= args.unsafe_threshold, "unsafe", "safe"
                )
                normalized_labels = pd.Series(normalized_labels, index=frame.index)

            values = {}
            missing = []
            for feature in FEATURES:
                source_column = select_source_column(list(frame.columns), feature, column_map)
                if source_column is not None:
                    values[feature] = pd.to_numeric(frame[source_column], errors="coerce")
                    continue

                voltage_source = {
                    "ph": ("ph_v", "ph_v_to_ph"),
                    "tds_ppm": ("tds_v", "tds_v_to_ppm"),
                }.get(feature)
                if voltage_source and voltage_source[0] in frame and voltage_source[1] in calibration:
                    coefficients = calibration[voltage_source[1]]
                    if not isinstance(coefficients, list) or not coefficients:
                        raise ValueError(
                            f"Calibration {voltage_source[1]} must be a non-empty coefficient list"
                        )
                    source_values = pd.to_numeric(frame[voltage_source[0]], errors="coerce")
                    values[feature] = polynomial(source_values, coefficients)
                    continue
                missing.append(feature)

            if missing:
                raise ValueError(
                    f"{csv_path}: missing required features {missing}. Map calibrated columns with "
                    "--column-map; voltage inputs also need --calibration-json. Do not substitute "
                    "unconverted sensor voltages or fabricated values."
                )

            feature_frame = pd.DataFrame({feature: values[feature] for feature in FEATURES})
            labels = pd.Series(normalized_labels, index=frame.index, dtype="string")
            valid = feature_frame.notna().all(axis=1) & labels.isin(LABELS)
            invalid_count = int((~valid).sum())
            if invalid_count and not args.drop_invalid:
                bad_labels = sorted(set(labels[~labels.isin(LABELS)].dropna().astype(str)))
                raise ValueError(
                    f"{csv_path}: {invalid_count} invalid rows (missing/non-numeric feature or "
                    f"unsupported label {bad_labels}); rerun with --drop-invalid to drop them"
                )
            dropped_rows += invalid_count
            feature_frame = feature_frame.loc[valid].reset_index(drop=True)
            labels = labels.loc[valid].reset_index(drop=True)
            if feature_frame.empty:
                raise ValueError(f"{csv_path}: no valid rows remain")
            unique_labels = labels.unique().tolist()
            if len(unique_labels) != 1:
                raise ValueError(
                    f"{csv_path}: each time-series CSV must have exactly one safety label; "
                    "split recordings at label changes"
                )

            dataset_part = feature_frame.copy()
            dataset_part.insert(0, "sample_id", sample_id)
            dataset_part["label"] = labels
            processed_frames.append(dataset_part)

            timestamp_column = next(
                (column for column in ("timestamp", "time_ms", "time") if column in frame),
                None,
            )
            if timestamp_column:
                timestamps = pd.to_numeric(frame.loc[valid, timestamp_column], errors="coerce")
                if timestamps.isna().any():
                    timestamps = pd.Series(np.arange(len(feature_frame)) * 1000)
            else:
                timestamps = pd.Series(np.arange(len(feature_frame)) * 1000)
            edge_part = feature_frame.copy()
            edge_part.insert(0, "timestamp", timestamps.to_numpy())
            label = unique_labels[0]
            safe_stem = re.sub(r"[^A-Za-z0-9_.-]+", "_", csv_path.stem)
            edge_path = output_dir / "edge_impulse" / label / f"{sample_id}.{safe_stem}.csv"
            edge_files.append((edge_path, edge_part))

        dataset = pd.concat(processed_frames, ignore_index=True)
        # Explicitly assert the model inputs and their order at the export boundary.
        if list(dataset.columns[1:6]) != FEATURES or not bool(dataset["label"].isin(LABELS).all()):
            raise AssertionError("Prepared dataset violated the five-feature contract")

        output_dir.mkdir(parents=True, exist_ok=True)
        dataset.to_csv(output_dir / "dataset.csv", index=False)
        for edge_path, edge_part in edge_files:
            edge_path.parent.mkdir(parents=True, exist_ok=True)
            edge_part.to_csv(edge_path, index=False)

        manifest = {
            "feature_names": FEATURES,
            "feature_order": FEATURES,
            "labels": LABELS,
            "label_column": "label",
            "sample_id_column": "sample_id",
            "rows": int(len(dataset)),
            "samples": sorted(dataset["sample_id"].astype(str).unique().tolist()),
            "source_files": [str(path) for path in input_files],
            "edge_impulse_files": len(edge_files),
            "dropped_sensor_columns": dropped_turbidity_columns,
            "dropped_invalid_rows": dropped_rows,
        }
        (output_dir / "manifest.json").write_text(
            json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
        )
        print(f"Prepared {len(dataset)} rows from {len(input_files)} CSV files")
        print(f"Five feature columns in order: {', '.join(FEATURES)}")
        print(f"Labels: {', '.join(sorted(dataset['label'].unique()))}")
        print(f"Output: {output_dir}")
        if dropped_turbidity_columns:
            print(f"Removed {dropped_turbidity_columns} excluded sensor column(s)")
        if dropped_rows:
            print(f"Dropped {dropped_rows} invalid row(s) by request")
        return 0
    except (OSError, ValueError, json.JSONDecodeError, pd.errors.ParserError) as error:
        print(f"prepare_dataset: error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
