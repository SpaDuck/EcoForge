"""Exact coverage of stateless entry predicates, plus a small offline replay oracle."""
from .contracts import PerceptionStimulus, Report, WeatherType, ue_float


def _ue_row(row):
    return {k: ue_float(v) if isinstance(v, float) else v for k, v in row.items()}


def gate(minute):
    return "Day" if 360 <= minute < 1080 else "Dusk" if 1080 <= minute < 1200 else "Night"


def predicates(row):
    if "Stimulus" in row:
        return {
            "minute": lambda t: row["TimeGate"] in ("Any", gate(t)),
            row["Stimulus"]: lambda d: d is not None and 0 <= d <= row["TriggerRadius"],
        }
    if "RequiredWeather" in row:
        return {"weather": lambda w: w == row["RequiredWeather"],
                "humidity": lambda h: h >= row["MinHumidity"]}
    if "MinAffinity" in row:
        return {
            "affinity": lambda a: row["MinAffinity"] <= a < row["MaxAffinityExclusive"],
            "PlayerNear": lambda d: d is not None and 0 <= d <= row["InteractRadius"],
        }
    return None


def _cuts(values, limit):
    points = sorted({0, limit, *(v for v in values if 0 <= v <= limit)})
    interior = {ue_float((a + b) / 2) for a, b in zip(points, points[1:])}
    return sorted(interior.union(points))


def _axes(rows, sense):
    axes = {
        "minute": [0, 360, 1080, 1200],
        "weather": [w.value for w in WeatherType],
        "humidity": _cuts([r["MinHumidity"] for r in rows if "MinHumidity" in r], 1),
        "affinity": list(range(101)),
    }
    for stimulus in PerceptionStimulus:
        limits = []
        for r in rows:
            if r.get("Stimulus") == stimulus:
                limits.extend((r["TriggerRadius"], r["SafeRadius"]))
            if stimulus == "PlayerNear" and "InteractRadius" in r:
                limits.append(r["InteractRadius"])
        axes[stimulus.value] = [None, *_cuts(limits, sense)]
    return axes


def _box(axes, conditions):
    # One bit per equivalence class. A tuple of masks denotes their Cartesian product.
    return tuple(sum(1 << i for i, v in enumerate(values)
                     if key not in conditions or conditions[key](v))
                 for key, values in axes.items())


def _subtract(box, cover):
    intersection = tuple(a & b for a, b in zip(box, cover))
    if not all(intersection):
        yield box
        return
    # Split on the first axis where a point falls outside the intersection.
    for i, (a, b) in enumerate(zip(box, intersection)):
        if a != b:
            yield intersection[:i] + (a ^ b,) + box[i + 1:]


def check_shadowing(rows, sense, *, runtime_unknown=()):
    """Rows must already be in arbitration order. Never infer coverage from missing samples."""
    report = Report()
    rows = [_ue_row(row) for row in rows]
    axes = _axes(rows, ue_float(sense))
    safe = {r["Name"]: r["SafeRadius"] for r in rows if "SafeRadius" in r}
    covers = []
    uncertain = []
    for row in rows:
        name = row["Name"]
        conditions = predicates(row)
        if conditions is None or name in runtime_unknown:
            uncertain.append(name)
            report.add("shadow", "UNKNOWN", name, name, "runtime evaluation",
                       severity="warning", stage="shadow", message="依赖未建模的场景或历史状态")
            continue
        box = _box(axes, conditions)
        if not all(box):
            report.add("shadow", "UNSAT", name, name, "non-empty match", stage="shadow")
            continue
        remaining = [box]
        blockers = []
        for earlier, cover in covers:
            reduced = [part for region in remaining for part in _subtract(region, cover)]
            if reduced != remaining:
                blockers.append(earlier)
            remaining = reduced
            if not remaining:
                break
        # A wider hold band can outlive every matching entry predicate. Without
        # target history we cannot conclude permanent suppression in that case.
        if not remaining and name in safe and any(
                b in safe and safe[b] < safe[name] for b in blockers):
            report.add("shadow", "UNKNOWN", name, blockers, "runtime hold state",
                       severity="warning", stage="shadow", message="进入条件被覆盖，但退出半径更大")
        elif not remaining:
            report.add("shadow", "SHADOWED", name, blockers, "at least one winning context",
                       stage="shadow", message=f"{name} 被前序行 {', '.join(blockers)} 完全覆盖")
        elif uncertain:
            report.add("shadow", "UNKNOWN", name, uncertain.copy(), "runtime evaluation",
                       severity="warning", stage="shadow", message="前序行依赖未建模条件")
        else:
            report.witnesses[name] = {
                key: values[(mask & -mask).bit_length() - 1]
                for (key, values), mask in zip(axes.items(), remaining[0])
            }
        covers.append((name, box))
    return report


def decide(rows, schedule, snapshot, held=frozenset()):
    """Offline replay for one fixed target per stimulus. Refresh even preempted locks."""
    active = set()
    winner = None
    for raw in rows:
        row = _ue_row(raw)
        conditions = predicates(row)
        if "Stimulus" in row:
            distance = snapshot.get(row["Stimulus"])
            limit = row["SafeRadius"] if row["Name"] in held else row["TriggerRadius"]
            hit = (conditions["minute"](snapshot["minute"]) and distance is not None
                   and 0 <= distance and
                   (distance < limit if row["Name"] in held else distance <= limit))
            if hit:
                active.add(row["Name"])
        else:
            hit = all(test(snapshot.get(key)) for key, test in conditions.items())
        if hit and winner is None:
            winner = row
    if winner is None:
        winner = next(r for r in schedule
                      if r["StartMinute"] <= snapshot["minute"] < r["EndMinute"])
    return winner, active
