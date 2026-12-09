"""Small PPO for a fixed-architecture MLP policy, plus a numpy-only policy for runtime."""
from __future__ import annotations

import math

import numpy as np
import torch
from torch import nn

HIDDEN = (128, 128, 128)


def mlp(inp: int, out: int) -> nn.Sequential:
    layers: list[nn.Module] = []
    last = inp
    for h in HIDDEN:
        layers += [nn.Linear(last, h), nn.ELU()]
        last = h
    layers.append(nn.Linear(last, out))
    return nn.Sequential(*layers)


class ActorCritic(nn.Module):
    def __init__(self, obs_dim: int, act_dim: int):
        super().__init__()
        self.actor = mlp(obs_dim, act_dim)
        self.critic = mlp(obs_dim, 1)
        self.log_std = nn.Parameter(torch.full((act_dim,), math.log(0.8)))
        self.register_buffer("obs_mean", torch.zeros(obs_dim))
        self.register_buffer("obs_var", torch.ones(obs_dim))
        self.register_buffer("obs_count", torch.tensor(1e-4))

    def norm(self, obs: torch.Tensor) -> torch.Tensor:
        return (obs - self.obs_mean) / torch.sqrt(self.obs_var + 1e-6)

    @torch.no_grad()
    def update_norm(self, obs: torch.Tensor) -> None:
        n = obs.shape[0]
        mean, var = obs.mean(0), obs.var(0)
        total = self.obs_count + n
        delta = mean - self.obs_mean
        self.obs_var.copy_(
            (self.obs_var * self.obs_count + var * n + delta**2 * self.obs_count * n / total) / total
        )
        self.obs_mean.add_(delta * n / total)
        self.obs_count.copy_(total)

    def dist(self, obs: torch.Tensor) -> torch.distributions.Normal:
        return torch.distributions.Normal(self.actor(self.norm(obs)), self.log_std.exp())

    def value(self, obs: torch.Tensor) -> torch.Tensor:
        return self.critic(self.norm(obs)).squeeze(-1)

    def export(self, path: str, meta: dict) -> None:
        """Weights only, in the order a hand-written forward pass needs them."""
        arrays = {
            "obs_mean": self.obs_mean.cpu().numpy(),
            "obs_std": torch.sqrt(self.obs_var + 1e-6).cpu().numpy(),
        }
        linears = [l for l in self.actor if isinstance(l, nn.Linear)]
        for i, layer in enumerate(linears):
            arrays[f"w{i}"] = layer.weight.detach().cpu().numpy()
            arrays[f"b{i}"] = layer.bias.detach().cpu().numpy()
        arrays["n_layers"] = np.array(len(linears))
        arrays["meta"] = np.array(repr(meta))
        np.savez(path, **arrays)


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


def ppo_update(ac: ActorCritic, opt: torch.optim.Optimizer, batch: dict, *, epochs: int = 5,
               minibatches: int = 4, clip: float = 0.2, ent_coef: float = 0.003,
               target_kl: float = 0.01) -> dict:
    n = batch["obs"].shape[0]
    adv = batch["adv"]
    adv = (adv - adv.mean()) / (adv.std() + 1e-8)
    stats = {}
    for _ in range(epochs):
        for idx in torch.randperm(n, device=adv.device).chunk(minibatches):
            dist = ac.dist(batch["obs"][idx])
            logp = dist.log_prob(batch["act"][idx]).sum(-1)
            ratio = (logp - batch["logp"][idx]).exp()
            a = adv[idx]
            pi_loss = -torch.min(ratio * a, ratio.clamp(1 - clip, 1 + clip) * a).mean()
            v_loss = (ac.value(batch["obs"][idx]) - batch["ret"][idx]).pow(2).mean()
            entropy = dist.entropy().sum(-1).mean()
            loss = pi_loss + 0.5 * v_loss - ent_coef * entropy
            opt.zero_grad()
            loss.backward()
            nn.utils.clip_grad_norm_(ac.parameters(), 1.0)
            opt.step()
            with torch.no_grad():
                kl = (batch["logp"][idx] - logp).mean().item()
            # Adaptive step size: keep each update near the target KL.
            lr = opt.param_groups[0]["lr"]
            if kl > 2 * target_kl:
                lr = max(lr / 1.5, 1e-5)
            elif kl < target_kl / 2:
                lr = min(lr * 1.5, 3e-3)
            opt.param_groups[0]["lr"] = lr
            stats = {"kl": kl, "v_loss": v_loss.item(), "lr": lr, "std": ac.log_std.exp().mean().item()}
    return stats
