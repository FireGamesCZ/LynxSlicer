"""OrcaSlicer statistics JSON -> inventory plan: {"slots": {key: {"total_g", "by_layer_g"}}, "layer_time_s"}.

layer_time_s (cumulative seconds per layer) is missing from plans made before it, or when the statistics give no
layer times."""


def plan_from_statistics(stats):
    filaments = stats["summary"]["filaments"]
    layers = stats.get("layers", [])
    ids = [str(f["id"]) for f in filaments]
    used = []  # per layer: {filament id: grams}
    for i, layer in enumerate(layers):
        if "filaments" in layer:
            used.append({str(f["id"]): f["weight"] for f in layer["filaments"]})
        elif len(ids) == 1:  # older file: the layer total is that one filament's
            used.append({ids[0]: layer["weight"]})
        else:
            raise ValueError(f"layer {i + 1} has no per-filament weights and the plate uses {len(ids)} "
                             "filaments; slice again with a newer OrcaSlicer")
    slots = {}
    for f, key in zip(filaments, ids):
        total = float(f["weight"])
        cumulative, running = [], 0.0
        for u in used:
            running += u.get(key, 0.0)
            cumulative.append(running)
        # The flush has no layer in the data: spread what the layers miss in proportion to the
        # cumulative extrusion, so the flush grows where the filament is used.
        gap = total - running
        if gap > 0 and cumulative:
            cumulative = [c + gap * c / running if running else c for c in cumulative]
            if not running:
                cumulative[-1] += gap
        if cumulative:
            cumulative[-1] = total
        slots[key] = {"total_g": total, "by_layer_g": [round(c, 4) for c in cumulative]}
    plan = {"slots": slots}
    # Cumulative print time per layer: a percent of the print time (PrusaLink's M73 P) maps to a layer through it.
    times = [layer.get("time") for layer in layers]
    if times and all(isinstance(t, (int, float)) and t >= 0 for t in times) and sum(times) > 0:
        running, cumulative = 0.0, []
        for t in times:
            running += t
            cumulative.append(round(running, 3))
        plan["layer_time_s"] = cumulative
    return plan


def _merge(a, b):
    """Two filaments on one slot draw from one spool: add their totals and cumulative per-layer grams."""
    la, lb = a.get("by_layer_g", []), b.get("by_layer_g", [])
    n = max(len(la), len(lb))
    pad = lambda x: x + x[-1:] * (n - len(x)) if x else [0.0] * n  # cumulative: a finished filament stays at its total
    return {**a, "total_g": a["total_g"] + b["total_g"], "by_layer_g": [x + y for x, y in zip(pad(la), pad(lb))]}


def remap_plan(plan, mapping):
    """Rename filament-id slot keys to printer slot names; filaments on one slot are merged, an unmapped
    filament that is used is an error."""
    slots = {}
    for key, info in plan["slots"].items():
        if key not in mapping:
            if info["total_g"] > 0:
                raise ValueError(f"filament {key} is used but not assigned to a printer slot")
            continue
        slots[mapping[key]] = _merge(slots[mapping[key]], info) if mapping[key] in slots else info
    return {**plan, "slots": slots}


def default_mapping(plan):
    """The single-filament case: the only filament is on the external spool."""
    if len(plan["slots"]) != 1:
        raise ValueError(f"no default slot mapping for {len(plan['slots'])} filaments; assign each one")
    return {next(iter(plan["slots"])): "ext"}
