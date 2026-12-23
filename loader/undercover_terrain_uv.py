"""Bake a single UC terrain draw with its two original UV channels.

Try the blend map's domain first, then the unwrapped detail coordinates.
Neither domain may fold onto itself. The result is per draw, never shared
across different masks or UV layouts.
"""
import numpy as np


def _cross(x, y):
    return x[..., 0] * y[..., 1] - x[..., 1] * y[..., 0]


def _expand(counts):
    """Repeat each row by its interval length, returning row and local offset."""
    end = np.cumsum(counts)
    row = np.repeat(np.arange(len(counts)), counts)
    return row, np.arange(end[-1]) - (end - counts)[row]


def _injective(chart, other):
    # Both source UVs are packed shorts / 1024. Determinants on these binary
    # fractions are exact in float64. A collapsed source triangle or different
    # values at coincident chart vertices cannot be baked on this domain.
    area = _cross(chart[:, 1] - chart[:, 0], chart[:, 2] - chart[:, 0])
    if np.any(area == 0):
        return False
    points = chart.reshape(-1, 2)
    order = np.lexsort((points[:, 1], points[:, 0]))
    same = np.all(np.diff(points[order], axis=0) == 0, axis=1)
    if np.any(np.diff(other.reshape(-1, 2)[order], axis=0)[same] != 0):
        return False

    # Sweep along X, cull disjoint Y intervals, then apply the separating
    # axis test on the six edges. Shared edges and endpoints are allowed.
    lower, upper = chart.min(axis=1), chart.max(axis=1)
    order = np.argsort(lower[:, 0])
    left = lower[order, 0]
    lengths = np.searchsorted(left, upper[order, 0]) - np.arange(len(chart)) - 1
    if lengths.sum() > 12_000_000:
        return False
    for start in range(0, len(order), 512):
        i, offset = _expand(lengths[start:start + 512])
        i += start
        a, b = order[i], order[i + offset + 1]
        nearby = (lower[a, 1] < upper[b, 1]) & (lower[b, 1] < upper[a, 1])
        a, b = a[nearby], b[nearby]
        for _ in range(2):
            for j in range(3):
                if not len(a):
                    break
                origin = chart[a, j]
                edge = chart[a, (j + 1) % 3] - origin
                side = _cross(edge[:, None], chart[b] - origin[:, None])
                keep = np.any(side * area[a, None] > 0, axis=1)
                a, b = a[keep], b[keep]
            a, b = b, a
        if len(a):
            return False
    return True


def _extend(index):
    """Extend the nearest occupied scanline texels into unused atlas space."""
    for view in (index, index.T):
        valid = view >= 0
        length = view.shape[1]
        x = np.arange(length)
        left = np.maximum.accumulate(np.where(valid, x, -length), axis=1)
        right = np.minimum.accumulate(np.where(valid, x, 2 * length)[:, ::-1], axis=1)[:, ::-1]
        nearest = np.where(x - left <= right - x, left, right)
        view[:] = np.take_along_axis(view, nearest.clip(0, length - 1), axis=1)


def _pad_edges(xy, values, width, coords, index):
    """Give each bilinear footprint on an edge the closest source edge UV.

    A long, thin triangle may intersect a texel without covering its center.
    Fill only uncovered centers, using the same interpolation on both UVs.
    """
    distance = np.where(index >= 0, -1., np.inf)
    for first in range(0, len(xy), 1024):
        vertices = xy[first:first + 1024]
        source = values[first:first + 1024]
        a = vertices.reshape(-1, 2)
        edge = (np.roll(vertices, -1, axis=1) - vertices).reshape(-1, 2)
        steps = np.maximum(1, np.ceil(np.abs(edge).max(axis=1) * 2).astype(np.int64))
        row, offset = _expand(steps)
        t = offset / steps[row]
        at = a[row] + edge[row] * t[:, None]
        x, y = np.floor(at).astype(np.int64).T
        for dx, dy in ((0, 0), (1, 0), (0, 1), (1, 1)):
            target = (y + dy) * width + x + dx
            candidate = np.flatnonzero(distance[target] >= 0)
            cell = target[candidate]
            d = ((at[candidate, 0] - x[candidate] - dx) ** 2 +
                 (at[candidate, 1] - y[candidate] - dy) ** 2)
            np.minimum.at(distance, cell, d)
            chosen = candidate[d == distance[cell]]
            face, corner = np.divmod(row[chosen], 3)
            uv0 = source[face, corner]
            uv1 = source[face, (corner + 1) % 3]
            coords[target[chosen]] = uv0 + (uv1 - uv0) * t[chosen, None]
            index[target[chosen]] = target[chosen]


def raster_terrain_uv(values, width, height):
    """Return mesh UV and flat blend/detail sampling grids, or None on conflict.

    The returned mesh UV preserves face and corner indices. Bake it only with
    the current material's own mask, base, and detail. Use a clamp sampler.
    """
    q = np.asarray(values, dtype=np.float64)
    if q.ndim != 3 or q.shape[1:] != (3, 4) or not np.isfinite(q).all():
        raise ValueError("Expected UC terrain corners with both UV channels")
    if not len(q) or min(width, height) < 8:
        return None
    primary, secondary = q[..., :2], q[..., 2:]
    if not _injective(primary, secondary):
        if not _injective(secondary, primary):
            return None
        primary = secondary
    bounds = np.array([width, height])
    low, high = primary.min(axis=(0, 1)), primary.max(axis=(0, 1))
    # Two texels of padding isolate filtered edges. Quantize just once to
    # the actual target mesh precision before computing barycentric weights.
    uv = ((2 + (primary - low) * ((bounds - 4) / (high - low))) / bounds).astype('<f4')
    xy = uv.astype(np.float64) * bounds - .5
    edge1, edge2 = xy[:, 1] - xy[:, 0], xy[:, 2] - xy[:, 0]
    det = _cross(edge1, edge2)
    if np.any(det == 0):
        return None
    lower = np.ceil(xy.min(axis=1)).astype(np.int64)
    upper = np.floor(xy.max(axis=1)).astype(np.int64)
    size = upper - lower + 1
    counts = size[:, 0] * size[:, 1]
    if counts.sum() > 12_000_000:
        return None
    index = np.full(width * height, -1, np.int32)
    coords = np.empty((width * height, 4))
    for start in range(0, len(counts), 1024):
        face, offset = _expand(counts[start:start + 1024])
        face += start
        x = lower[face, 0] + offset % size[face, 0]
        y = lower[face, 1] + offset // size[face, 0]
        delta = np.stack((x, y), axis=1) - xy[face, 0]
        b = _cross(delta, edge2[face]) / det[face]
        c = _cross(edge1[face], delta) / det[face]
        a = 1 - b - c
        inside = (a >= -1e-10) & (b >= -1e-10) & (c >= -1e-10)
        target = (y * width + x)[inside]
        bary = np.stack((a[inside], b[inside], c[inside]), axis=1)
        coords[target] = np.einsum("ij,ijk->ik", bary, q[face[inside]])
        index[target] = target
    if not np.any(index >= 0):
        return None
    _pad_edges(xy, q, width, coords, index)
    _extend(index.reshape(height, width))
    sampled = coords[index]
    return uv, sampled[:, :2], sampled[:, 2:]
