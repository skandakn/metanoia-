#!/usr/bin/env python3
"""Train a five-feature baseline and write grouped evaluation reports."""

from __future__ import annotations

import argparse
import json
import sys
import warnings
from pathlib import Path

import joblib
import numpy as np
import pandas as pd
from sklearn.exceptions import ConvergenceWarning
from sklearn.inspection import permutation_importance
from sklearn.linear_model import LogisticRegression
from sklearn.metrics import (
    accuracy_score,
    classification_report,
    confusion_matrix,
    f1_score,
    precision_score,
    recall_score,
)
from sklearn.model_selection import GroupShuffleSplit
from sklearn.neural_network import MLPClassifier
from sklearn.pipeline import Pipeline
from sklearn.preprocessing import StandardScaler

from common import FEATURES, LABELS, LABEL_TO_ID, RANDOM_STATE


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=Path("data/processed/dataset.csv"))
    parser.add_argument("--output-dir", type=Path, default=Path("."))
    parser.add_argument("--test-size", type=float, default=0.25)
    parser.add_argument("--seed", type=int, default=RANDOM_STATE)
    parser.add_argument("--permutation-repeats", type=int, default=20)
    parser.add_argument(
        "--skip-tensorflow", action="store_true",
        help="Skip optional Keras model training; reports and sklearn baselines still run",
    )
    return parser.parse_args()


def group_holdout(
    labels: np.ndarray, groups: np.ndarray, test_size: float, seed: int
) -> tuple[np.ndarray, np.ndarray]:
    unique_groups = np.unique(groups)
    if len(unique_groups) < 4:
        raise ValueError(
            f"Need at least four independent sample_id groups for a grouped holdout; found "
            f"{len(unique_groups)}. Collect more separately labeled water samples."
        )
    splitter = GroupShuffleSplit(
        n_splits=500, test_size=test_size, random_state=seed
    )
    all_classes = set(LABELS)
    for train_idx, test_idx in splitter.split(np.zeros(len(labels)), labels, groups):
        if set(labels[train_idx]) == all_classes and set(labels[test_idx]) == all_classes:
            return train_idx, test_idx
    raise ValueError(
        "Could not find a grouped train/test split containing both labels on each side. "
        "Add more independently labeled safe and unsafe samples or change --test-size."
    )


def sample_level_results(
    probabilities: np.ndarray, labels: np.ndarray, groups: np.ndarray
) -> tuple[list[str], list[str], list[float]]:
    result = pd.DataFrame(
        {"group": groups, "label": labels, "unsafe_probability": probabilities}
    )
    if result.groupby("group")["label"].nunique().max() > 1:
        raise ValueError("A sample_id has multiple labels; resolve labeling before training")
    grouped = result.groupby("group", sort=True).agg(
        label=("label", "first"), unsafe_probability=("unsafe_probability", "mean")
    )
    truth = grouped["label"].astype(str).tolist()
    scores = grouped["unsafe_probability"].astype(float).tolist()
    predicted = ["unsafe" if score >= 0.5 else "safe" for score in scores]
    return truth, predicted, scores


def metrics_for(
    truth: list[str], predicted: list[str], labels: list[str] = LABELS
) -> dict:
    return {
        "sample_count": len(truth),
        "accuracy": float(accuracy_score(truth, predicted)),
        "f1_macro": float(f1_score(truth, predicted, labels=labels, average="macro", zero_division=0)),
        "f1_unsafe": float(f1_score(truth, predicted, pos_label="unsafe", zero_division=0)),
        "precision_unsafe": float(precision_score(truth, predicted, pos_label="unsafe", zero_division=0)),
        "recall_unsafe": float(recall_score(truth, predicted, pos_label="unsafe", zero_division=0)),
        "confusion_matrix_labels": labels,
        "confusion_matrix": confusion_matrix(truth, predicted, labels=labels).tolist(),
        "classification_report": classification_report(
            truth, predicted, labels=labels, output_dict=True, zero_division=0
        ),
    }


def build_mlp(seed: int) -> Pipeline:
    return Pipeline(
        [
            ("scale", StandardScaler()),
            (
                "classifier",
                MLPClassifier(
                    hidden_layer_sizes=(16, 8),
                    activation="relu",
                    solver="adam",
                    alpha=0.001,
                    learning_rate_init=0.003,
                    max_iter=1500,
                    random_state=seed,
                    early_stopping=False,
                ),
            ),
        ]
    )


def main() -> int:
    args = parse_args()
    try:
        data = pd.read_csv(args.input)
        required = ["sample_id", *FEATURES, "label"]
        missing = [column for column in required if column not in data.columns]
        if missing:
            raise ValueError(f"Input is missing required columns: {missing}")
        if data["label"].isna().any() or not data["label"].isin(LABELS).all():
            raise ValueError("Labels must be non-empty lowercase safe/unsafe values")
        X = data.loc[:, FEATURES].apply(pd.to_numeric, errors="coerce")
        if X.isna().any().any() or not np.isfinite(X.to_numpy()).all():
            raise ValueError("Features must be finite numeric values")
        y = data["label"].astype(str).to_numpy()
        groups = data["sample_id"].astype(str).to_numpy()
        train_idx, test_idx = group_holdout(y, groups, args.test_size, args.seed)
        X_train, X_test = X.iloc[train_idx], X.iloc[test_idx]
        y_train, y_test = y[train_idx], y[test_idx]
        groups_test = groups[test_idx]

        output_dir = args.output_dir
        (output_dir / "models").mkdir(parents=True, exist_ok=True)
        (output_dir / "reports").mkdir(parents=True, exist_ok=True)
        results = {
            "feature_order": FEATURES,
            "input_features": len(FEATURES),
            "train_samples": sorted(set(groups[train_idx])),
            "test_samples": sorted(set(groups_test)),
            "metrics_unit": "held-out sample_id; row probabilities averaged within sample",
            "models": {},
        }

        classifiers = {
            "logistic_regression": Pipeline(
                [("scale", StandardScaler()), ("classifier", LogisticRegression(
                    max_iter=2000, class_weight="balanced", random_state=args.seed
                ))]
            ),
            "mlp": build_mlp(args.seed),
        }
        predictions = {}
        for name, model in classifiers.items():
            with warnings.catch_warnings():
                warnings.filterwarnings("ignore", category=ConvergenceWarning)
                model.fit(X_train.loc[:, FEATURES], y_train)
            probabilities = model.predict_proba(X_test.loc[:, FEATURES])
            class_index = list(model.classes_).index("unsafe")
            sample_truth, sample_predicted, sample_scores = sample_level_results(
                probabilities[:, class_index], y_test, groups_test
            )
            results["models"][name] = metrics_for(sample_truth, sample_predicted)
            predictions[name] = (sample_truth, sample_scores)
            joblib.dump(model, output_dir / "models" / f"{name}.joblib")

        mlp = classifiers["mlp"]
        importance = permutation_importance(
            mlp,
            X_test.loc[:, FEATURES],
            y_test,
            scoring="f1_macro",
            n_repeats=args.permutation_repeats,
            random_state=args.seed,
        )
        importance_frame = pd.DataFrame(
            {
                "feature": FEATURES,
                "permutation_f1_macro_mean": importance.importances_mean,
                "permutation_f1_macro_std": importance.importances_std,
            }
        ).sort_values("permutation_f1_macro_mean", ascending=False)
        importance_frame.to_csv(output_dir / "reports" / "feature_importance.csv", index=False)

        ablation_rows = []
        for omitted_feature in [None, *FEATURES]:
            selected_features = [f for f in FEATURES if f != omitted_feature]
            ablation_model = build_mlp(args.seed)
            with warnings.catch_warnings():
                warnings.filterwarnings("ignore", category=ConvergenceWarning)
                ablation_model.fit(X_train.loc[:, selected_features], y_train)
            probabilities = ablation_model.predict_proba(X_test.loc[:, selected_features])
            unsafe_index = list(ablation_model.classes_).index("unsafe")
            truth, predicted, _ = sample_level_results(
                probabilities[:, unsafe_index], y_test, groups_test
            )
            scores = metrics_for(truth, predicted)
            ablation_rows.append(
                {
                    "ablation": "all_five_features" if omitted_feature is None else f"without_{omitted_feature}",
                    "features": ",".join(selected_features),
                    "feature_count": len(selected_features),
                    "accuracy": scores["accuracy"],
                    "f1_macro": scores["f1_macro"],
                    "f1_unsafe": scores["f1_unsafe"],
                    "confusion_matrix_safe_unsafe": json.dumps(scores["confusion_matrix"]),
                }
            )
        pd.DataFrame(ablation_rows).to_csv(output_dir / "reports" / "ablation.csv", index=False)
        results["feature_ablation"] = (
            "Five-feature-only baseline plus leave-one-feature-out sensitivity; excluded sensor "
            "columns are never included in training or evaluation."
        )

        if not args.skip_tensorflow:
            import tensorflow as tf

            normalization = tf.keras.layers.Normalization(axis=-1, name="feature_normalization")
            normalization.adapt(X_train.loc[:, FEATURES].to_numpy(dtype=np.float32))
            keras_model = tf.keras.Sequential(
                [
                    tf.keras.Input(shape=(len(FEATURES),), name="sensor_features"),
                    normalization,
                    tf.keras.layers.Dense(8, activation="relu", name="hidden_8"),
                    tf.keras.layers.Dense(1, activation="sigmoid", name="unsafe_probability"),
                ],
                name="metanoia_bacteria_classifier",
            )
            keras_model.compile(
                optimizer=tf.keras.optimizers.Adam(learning_rate=0.003),
                loss="binary_crossentropy",
                metrics=["accuracy"],
            )
            counts = pd.Series(y_train).value_counts()
            class_weight = {
                LABEL_TO_ID[label]: len(y_train) / (len(LABELS) * int(counts[label]))
                for label in LABELS
            }
            encoded_y = np.array([LABEL_TO_ID[label] for label in y_train], dtype=np.float32)
            keras_model.fit(
                X_train.loc[:, FEATURES].to_numpy(dtype=np.float32),
                encoded_y,
                epochs=150,
                batch_size=min(32, max(4, len(X_train) // 4)),
                validation_split=0.0,
                class_weight=class_weight,
                verbose=0,
                callbacks=[
                    tf.keras.callbacks.EarlyStopping(
                        monitor="loss", patience=12, restore_best_weights=True
                    )
                ],
            )
            keras_scores = keras_model.predict(
                X_test.loc[:, FEATURES].to_numpy(dtype=np.float32), verbose=0
            ).reshape(-1)
            truth, predicted, _ = sample_level_results(keras_scores, y_test, groups_test)
            results["models"]["tiny_keras"] = metrics_for(truth, predicted)
            keras_model.save(output_dir / "models" / "bacteria_classifier.keras")

        (output_dir / "reports" / "metrics.json").write_text(
            json.dumps(results, indent=2) + "\n", encoding="utf-8"
        )
        print(f"Feature order: {', '.join(FEATURES)}")
        print(f"Grouped train samples: {', '.join(results['train_samples'])}")
        print(f"Grouped test samples: {', '.join(results['test_samples'])}")
        print(f"Reports and models written beneath {output_dir}")
        return 0
    except (OSError, ValueError, ImportError, KeyError) as error:
        print(f"train_baseline: error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
