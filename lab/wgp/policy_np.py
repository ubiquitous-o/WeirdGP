"""The policy's forward pass with numpy only (no torch): what the game's sidecar runs,
so a shipped build needs just numpy and mujoco."""
from __future__ import annotations

import numpy as np


class NumpyPolicy:
    """Deterministic policy forward pass without torch: what the game will implement."""

    def __init__(self, path: str):
        z = np.load(path)
        self.mean, self.std = z["obs_mean"], z["obs_std"]
        n = int(z["n_layers"])
        self.layers = [(z[f"w{i}"], z[f"b{i}"]) for i in range(n)]

    def __call__(self, obs: np.ndarray) -> np.ndarray:
        x = (obs - self.mean) / self.std
        for i, (w, b) in enumerate(self.layers):
            x = x @ w.T + b
            if i < len(self.layers) - 1:
                x = np.where(x > 0, x, np.expm1(np.minimum(x, 0)))  # ELU
        return np.clip(x, -1.0, 1.0)
