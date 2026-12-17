"""Export predictions on held-out runs.

Loss timestamps remain firmware proxies until independently checked against
observer logs; see docs/VALIDATION.md.
"""

import argparse
import contextlib
import csv
import json
from pathlib import Path

import numpy as np
from pipeline import FEATURES, rows


def predict_tree_label(nodes, feature_row):
    x = np.array([float(feature_row[k]) for k in FEATURES], dtype=np.float32)
    idx = 0
    while nodes[idx]["feature"] != -1:
        node = nodes[idx]
        idx = node["left"] if x[node["feature"]] <= node["threshold"] else node["right"]
    return nodes[idx]["label"]


def export_event_inputs(runs_dir, model_dir, output_dir):
    model = json.loads((Path(model_dir) / "model.json").read_text(encoding="utf-8"))
    report = json.loads((Path(model_dir) / "evaluation.json").read_text(encoding="utf-8"))

    out = Path(output_dir)
    out.mkdir(parents=True, exist_ok=True)

    specs = [
        ("warnings", ["run_id", "t_ms"]),
        ("losses", ["run_id", "t_ms"]),
        ("coverage", ["run_id", "start_ms", "end_ms"]),
    ]

    with contextlib.ExitStack() as stack:
        writers = {}
        for name, header in specs:
            handle = stack.enter_context(open(out / f"{name}.csv", "w", newline=""))
            writer = csv.writer(handle)
            writer.writerow(header)
            writers[name] = writer

        for run_id in report["test_runs"]:
            run_path = Path(runs_dir) / run_id
            for feat_row in rows(run_path / "features.csv"):
                if predict_tree_label(model["nodes"], feat_row) == 2:
                    writers["warnings"].writerow([run_id, feat_row["end_ms"]])

            start = None
            prev = None
            for sample in rows(run_path / "samples.csv"):
                t_ms = int(sample["t_ms"])
                if prev is None:
                    start = t_ms
                else:
                    if t_ms - int(prev["t_ms"]) > 600:
                        writers["coverage"].writerow([run_id, start, prev["t_ms"]])
                        start = t_ms

                    delta = (int(sample["loss_count"]) - int(prev["loss_count"])) % (2**32)
                    if delta == 1:
                        age = (int(sample["tick_ms"]) - int(sample["last_loss_tick"])) % (2**32)
                        writers["losses"].writerow([run_id, t_ms - age])
                    elif delta > 1:
                        raise ValueError(
                            f"{run_id}: {delta} losses between packets; missing event timestamps. "
                            "Do not score partial output; annotate all events independently."
                        )
                prev = sample

            if prev is not None:
                writers["coverage"].writerow([run_id, start, prev["t_ms"]])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("runs")
    parser.add_argument("model_dir")
    parser.add_argument("output")
    args = parser.parse_args()
    export_event_inputs(args.runs, args.model_dir, args.output)


if __name__ == "__main__":
    main()
