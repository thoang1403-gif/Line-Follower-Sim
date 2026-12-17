"""Train a bounded decision tree from GUI features + independently reviewed labels.

No auto-labeling from predictions. Test split is by complete run, never by window.
"""

import argparse
import csv
import datetime
import hashlib
import json
from pathlib import Path

import numpy as np
from sklearn.metrics import classification_report, confusion_matrix
from sklearn.model_selection import GroupShuffleSplit
from sklearn.tree import DecisionTreeClassifier

FEATURES = [
    "sensor_changes_s",
    "reversals_s",
    "pid_std",
    "pid_delta_mean",
    "pwm_diff_mean",
    "search_fraction",
    "search_entries_s",
    "pid_abs_mean",
    "base_mean",
]
CLASSES = ["stable", "oscillating", "risk"]


def rows(path):
    with open(path, encoding="utf-8-sig", newline="") as handle:
        return list(csv.DictReader(handle))


def load_labeled_windows(root, allow_sim):
    data = []
    configs = set()
    sources = set()

    for features_path in Path(root).glob("*/features.csv"):
        labels_path = features_path.parent / "labels.csv"
        if not labels_path.exists():
            continue

        reviewed = {r["prediction_id"]: r["label"] for r in rows(labels_path)}
        for row in rows(features_path):
            label = reviewed.get(row["prediction_id"])
            if label not in CLASSES:
                continue
            if row["origin"] != "real" and not allow_sim:
                continue

            sources.add(row["origin"])
            configs.add((int(row["window_ms"]), float(row["deadband"]), int(row["max_gap_ms"])))
            data.append((row, label))

    if len(configs) != 1:
        raise ValueError("Need reviewed data with one feature configuration")
    return data, next(iter(configs)), sources


def serialize_tree(model):
    tree = model.tree_
    nodes = []
    for i in range(tree.node_count):
        is_leaf = tree.children_left[i] == -1
        nodes.append(
            dict(
                feature=-1 if is_leaf else int(tree.feature[i]),
                left=int(tree.children_left[i]),
                right=int(tree.children_right[i]),
                label=int(model.classes_[np.argmax(tree.value[i])]) if is_leaf else -1,
                threshold=float(tree.threshold[i]),
            )
        )
    return nodes


def train(root, out, allow_sim=False):
    data, (window, deadband, gap), sources = load_labeled_windows(root, allow_sim)

    groups = np.array([row["run_id"] for row, _ in data])
    X = np.array([[float(row[k]) for k in FEATURES] for row, _ in data])
    y = np.array([CLASSES.index(label) for _, label in data])

    if len(set(groups)) < 6:
        raise ValueError("Need >=6 independent labeled runs; collect more runs for a credible evaluation")
    if not np.isfinite(X).all():
        raise ValueError("Nonfinite feature")

    splitter = GroupShuffleSplit(n_splits=1, test_size=0.33, random_state=42)
    train_idx, test_idx = next(splitter.split(X, y, groups))
    if set(y[train_idx]) != {0, 1, 2} or set(y[test_idx]) != {0, 1, 2}:
        raise ValueError(
            "All three labels must occur in both run partitions; "
            "collect more runs, do not tune the test split"
        )

    model = DecisionTreeClassifier(
        max_depth=5,
        min_samples_leaf=5,
        class_weight="balanced",
        random_state=42,
    ).fit(X[train_idx], y[train_idx])
    pred = model.predict(X[test_idx])

    src = "real" if sources == {"real"} else "simulation"
    artifact = dict(
        schema="lf-tree-v1",
        task="current_state",
        features=FEATURES,
        classes=CLASSES,
        training_source=src,
        config=dict(window_ms=window, deadband=deadband, max_gap_ms=gap),
        nodes=serialize_tree(model),
    )
    artifact["model_id"] = hashlib.sha256(
        json.dumps(artifact, sort_keys=True).encode()
    ).hexdigest()[:16]

    report = dict(
        training_source=src,
        train_runs=sorted(set(groups[train_idx])),
        test_runs=sorted(set(groups[test_idx])),
        train_windows=len(train_idx),
        test_windows=len(test_idx),
        confusion_matrix=confusion_matrix(y[test_idx], pred, labels=[0, 1, 2]).tolist(),
        classification=classification_report(
            y[test_idx],
            pred,
            labels=[0, 1, 2],
            target_names=CLASSES,
            output_dict=True,
            zero_division=0,
        ),
        warning=(
            "Current-state classification only. No demonstrated early warning "
            "or optimum PWM. Simulation is not vehicle validation."
        ),
    )

    out_dir = Path(out)
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "model.json").write_text(json.dumps(artifact, indent=2), encoding="utf-8")
    (out_dir / "evaluation.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    with open(out_dir / "parity.csv", "w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(FEATURES + ["expected"])
        writer.writerows([list(x) + [int(p)] for x, p in zip(X, model.predict(X))])

    print(json.dumps(report, indent=2))


def label_interval(run, start, end, label):
    if label not in CLASSES or start > end:
        raise ValueError("Invalid interval/label")

    labels_path = Path(run) / "labels.csv"
    now_utc = datetime.datetime.now(datetime.timezone.utc).isoformat()
    with open(labels_path, "a", encoding="utf-8", newline="") as handle:
        writer = csv.writer(handle)
        for row in rows(Path(run) / "features.csv"):
            if start <= int(row["start_ms"]) and int(row["end_ms"]) <= end:
                writer.writerow([
                    row["run_id"],
                    row["prediction_id"],
                    row["start_ms"],
                    row["end_ms"],
                    row["predicted"],
                    label,
                    now_utc,
                    "offline_review",
                ])


def main():
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="cmd", required=True)

    train_cmd = sub.add_parser("train")
    train_cmd.add_argument("runs")
    train_cmd.add_argument("output")
    train_cmd.add_argument("--allow-simulation", action="store_true")

    label_cmd = sub.add_parser("label")
    label_cmd.add_argument("run")
    label_cmd.add_argument("start", type=int)
    label_cmd.add_argument("end", type=int)
    label_cmd.add_argument("label", choices=CLASSES)

    args = parser.parse_args()
    if args.cmd == "train":
        train(args.runs, args.output, args.allow_simulation)
    else:
        label_interval(args.run, args.start, args.end, args.label)


if __name__ == "__main__":
    main()
