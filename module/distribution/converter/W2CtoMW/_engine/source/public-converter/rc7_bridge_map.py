"""Map trace for the installed Rainbow Bridge and loop ramp."""

from functools import lru_cache
import json
from pathlib import Path

import numpy as np

from calculate_port import read_graph
from tri_city_connection import render_axes


@lru_cache(maxsize=2)
def read_trace(recipes=Path(__file__).with_name("rc7-native")):
    trace = json.loads((recipes / "rainbow-bridge-map.json").read_bytes())
    route = np.asarray(trace["route"], dtype=float)
    anchors = np.asarray(trace["anchors"], dtype=float)
    if (trace["schema"] != 1 or route.ndim != 2 or route.shape[1] != 3
            or len(route) < 2 or anchors.shape[1:] != (3,)
            or not np.isfinite(route).all() or not np.isfinite(anchors).all()):
        raise ValueError("Invalid authored Rainbow Bridge map trace")
    return route, anchors


def verify_trace(road, recipes):
    _, anchors = read_trace(recipes)
    nodes, edges, _ = read_graph(road)
    live = render_axes(nodes[np.unique(edges)])
    if any(np.min(np.linalg.norm(live - point, axis=1)) > .1 for point in anchors):
        raise ValueError("The generated bridge road and map use different anchors")
