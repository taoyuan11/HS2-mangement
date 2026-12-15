"""Exact dense image derivatives for fitting independent material responses.

Only calibration consumes reference images. The search can sample the gradients,
but acceptance still requires unmodified rerenders and the regular comparator.
"""

import numpy as np


def box(a, size=7):
    # Half-sample symmetric extension makes the box filter its own transpose.
    import cv2
    return cv2.boxFilter(a, -1, (size, size), normalize=True, borderType=cv2.BORDER_REFLECT)


def derivatives(target, preview, weights):
    """Gradient of weighted 1-SSIM, separately per output channel, in 8-bit levels.

    The derivatives include every overlapping 7x7 window, even at the boundary
    of the foreground. The supplied visibility weights stay fixed for each step.
    Also return positive diagonal approximations for constant exposure and for
    changes finer than one window, to limit the step of a local least squares fit.
    """
    if target.ndim != 3 or target.shape[-1] != 3 or preview.shape != target.shape or weights.shape != target.shape[:2]:
        raise ValueError("Expected matching RGB frames and a 2D weight map")
    dtype = np.float64 if preview.dtype == np.float64 else np.float32
    a, b = np.asarray(target, dtype=dtype), np.asarray(preview, dtype=dtype)
    w = np.asarray(weights, dtype=dtype)[:, :, None]
    if np.any(w < 0) or not all(np.isfinite(v).all() for v in (w, a, b)):
        raise ValueError("Invalid visibility weights or frame values")
    u, v = box(a), box(b)
    correction = 49 / 48
    aa = np.maximum(0, box(a * a) - u * u) * correction
    bb = np.maximum(0, box(b * b) - v * v) * correction
    ab = (box(a * b) - u * v) * correction
    tone_den = u*u + v*v + 2.55**2
    shape_den = aa + bb + 7.65**2
    tone = (2*u*v + 2.55**2) / tone_den
    shape = (2*ab + 7.65**2) / shape_den
    loss = (w * (1 - tone * shape)).sum(dtype=np.float64)
    dc = 2*w*shape*(tone*v - u) / tone_den
    # Reorder the window sums into three box filters. The centred covariance
    # derivative is linear in the two pixel values, including their mean terms.
    factor = 2*w*tone*correction / shape_den
    h = factor * shape
    slope = box(dc - h*v + factor*u) + b * box(h) - a * box(factor)
    # Local metric for a slowly varying gain, and the coefficient on a
    # high-frequency perturbation. Neither approximation enters the score.
    positive = np.maximum(shape, .08)
    coarse = 2*w*positive*(v + 12)**2 / tone_den + factor*positive*bb
    fine = np.maximum(0, box(factor * positive))
    return loss, slope, coarse, fine


def exposure_features(target, preview, weights, stride=3):
    """Reduce derivatives to a strided grid without aliasing a 2x2 coverage pattern."""
    if not isinstance(stride, int) or not 1 <= stride <= 15 or stride % 2 != 1:
        raise ValueError("Use an odd grid step between 1 and 15")
    _, slope, coarse, fine = derivatives(target, preview, weights)
    p = np.asarray(preview, dtype=np.float32)
    delta = p - target
    # Derivative of display sRGB with respect to a stop of linear illumination.
    rate = np.where(p > 10.31475, (p + 14.025) / 2.4, p) * np.float32(np.log(2))
    colour = delta / np.sqrt(delta*delta + 9) * rate
    # Pseudo-Huber curvature for the colour term.
    curvature = 9 * rate**2 / np.power(delta*delta + 9, 1.5)
    maps = (slope * rate, colour * weights[:, :, None], coarse * np.float32((np.log(2) / 2.4)**2),
            fine * rate**2, curvature * weights[:, :, None])
    return np.stack([box(m.mean(axis=2), stride)[::stride, ::stride] for m in maps], axis=2).astype('f')


def normal_equations(grid, xy, basis, scale=1.):
    """Project pixel sensitivities onto a material basis at sparse grid locations.

    Returns independent components for SSIM, colour, and the effect of changes in
    local detail. Neighbours belong to the same selected material class. Omitted
    pixels never wrap across edges or become zero-valued observations.
    """
    if (grid.ndim != 3 or grid.shape[-1] != 5 or xy.ndim != 2 or xy.shape[1] != 2
            or not np.issubdtype(xy.dtype, np.integer) or basis.ndim != 2 or len(basis) != len(xy)
            or not len(xy) or not 0 < scale < float("inf") or not np.isfinite(basis).all()):
        raise ValueError("Invalid material design or exposure grid")
    height, width = grid.shape[:2]
    x, y = xy.astype(np.int64).T
    if (np.any(x < 0) or np.any(y < 0) or np.any(x >= width) or np.any(y >= height)
            or len(np.unique(y * width + x)) != len(y)):
        raise ValueError("Duplicate or out-of-range grid point")
    lookup = np.full((height + 1, width + 1), -1, dtype=np.int32)
    lookup[y, x] = np.arange(len(y))
    values = grid[y, x]
    if not np.isfinite(values).all() or np.any(values[:, 2:] < -1.e-5):
        raise ValueError("Invalid exposure response")
    gradient = basis.T @ values[:, :2]
    coarse, fine, colour = np.maximum(0, values[:, 2:]).T
    h = basis.T @ (basis * coarse[:, None])
    c = basis.T @ (basis * colour[:, None])
    variation = np.zeros_like(h)
    for neighbor in (lookup[y, x+1], lookup[y+1, x]):
        include = neighbor >= 0
        if not include.any():
            continue
        pairs = neighbor[include]
        changes = basis[include] - basis[pairs]
        weight = .22 * (fine[include] + fine[pairs])
        variation += changes.T @ (changes * weight[:, None])
    return gradient * scale, np.stack([h, c, variation]) * scale


def response(gradient, hessian, penalty, colour, detail, count=None):
    """A damped Gauss-Newton proposal, optionally pruned by forward selection.

    Each additional feature explains the largest remaining change in the
    regularized quadratic, conditional on the previously selected features.
    """
    n = len(gradient)
    if (gradient.shape != (n, 2) or hessian.shape != (3, n, n) or n == 0 or penalty <= 0
            or not np.isfinite([penalty, colour, detail]).all() or colour < 0 or detail < 0
            or not np.isfinite(gradient).all() or not np.isfinite(hessian).all()
            or count is not None and (type(count) is not int or not 1 <= count <= n)):
        raise ValueError("Invalid normal equations or proposal settings")
    b = -(gradient[:, 0] + gradient[:, 1] * colour)
    h = np.tensordot([1., colour, detail], hessian, axes=1)
    h = (h + h.T) * .5 + np.eye(n) * penalty
    if count is None or count == n:
        return np.linalg.solve(h, b)
    remaining = h.copy()
    chosen = []
    result = np.zeros(n)
    for _ in range(count):
        gain = np.square(b - h @ result) / np.maximum(remaining.diagonal(), 1.e-12)
        gain[chosen] = 0
        j = int(np.argmax(gain))
        if gain[j] < 1.e-17 or remaining[j, j] <= 0:
            break
        chosen.append(j)
        remaining -= np.outer(remaining[j], remaining[j]) / remaining[j, j]
        result[chosen] = np.linalg.solve(h[np.ix_(chosen, chosen)], b[chosen])
    return result
