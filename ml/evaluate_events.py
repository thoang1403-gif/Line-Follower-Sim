"""Evaluate early-warning episodes against independently checked loss events.

Inputs CSV: warnings(run_id,t_ms), losses(run_id,t_ms), coverage(run_id,start_ms,end_ms).
Use HELD-OUT runs only. Uncovered events are reported, not silently scored as misses.
A warning must be strictly before loss, within horizon, with continuous coverage.
"""

import argparse
import csv
import json
import statistics


def read(path):
    with open(path, newline="", encoding="utf-8-sig") as handle:
        return list(csv.DictReader(handle))


def evaluate(warnings, losses, coverage, horizon=2000):
    def covered(run_id, start_ms, end_ms):
        return any(
            c["run_id"] == run_id
            and int(c["start_ms"]) <= start_ms
            and int(c["end_ms"]) >= end_ms
            for c in coverage
        )

    alarms = sorted(warnings, key=lambda r: (r["run_id"], int(r["t_ms"])))
    # Gộp các cảnh báo risk liên tiếp (phát mỗi 500 ms) thành từng đợt cảnh báo.
    episodes = []
    last_alarm_ms = {}
    for alarm in alarms:
        run_id = alarm["run_id"]
        t_ms = int(alarm["t_ms"])
        if run_id not in last_alarm_ms or t_ms - last_alarm_ms[run_id] > 750:
            episodes.append((run_id, t_ms))
        last_alarm_ms[run_id] = t_ms

    used = set()
    leads = []
    missed = 0
    unscored = 0

    for event in sorted(losses, key=lambda r: (r["run_id"], int(r["t_ms"]))):
        run_id = event["run_id"]
        t_ms = int(event["t_ms"])
        if not covered(run_id, t_ms - horizon, t_ms):
            unscored += 1
            continue

        candidates = [
            (idx, alarm_t)
            for idx, (ep_run, alarm_t) in enumerate(episodes)
            if idx not in used and ep_run == run_id and 0 < t_ms - alarm_t <= horizon
        ]
        if candidates:
            idx, alarm_t = candidates[0]
            used.add(idx)
            leads.append(t_ms - alarm_t)
        else:
            missed += 1

    false_alarms = sum(
        idx not in used
        and covered(ep_run, alarm_t, alarm_t + horizon)
        and not any(
            e["run_id"] == ep_run and 0 < int(e["t_ms"]) - alarm_t <= horizon
            for e in losses
        )
        for idx, (ep_run, alarm_t) in enumerate(episodes)
    )

    return dict(
        detected_events=len(leads),
        missed_events=missed,
        unscored_events=unscored,
        false_alarm_episodes=false_alarms,
        lead_ms=leads,
        median_lead_ms=statistics.median(leads) if leads else None,
        horizon_ms=horizon,
    )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("warnings")
    parser.add_argument("losses")
    parser.add_argument("coverage")
    parser.add_argument("--horizon-ms", type=int, default=2000)
    args = parser.parse_args()

    result = evaluate(read(args.warnings), read(args.losses), read(args.coverage), args.horizon_ms)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
