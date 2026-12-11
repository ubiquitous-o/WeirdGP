# WeirdGP

**English** | [日本語](README.ja.md)

**Who's the fastest everyday object?**

Binoculars, pliers, a 3D printer, a ladder… No legs, no wheels. Each one teaches itself to move with reinforcement learning (PPO on MuJoCo), then races the others on a night circuit.

![WeirdGP](docs/media/weirdgp.gif)

▶ Play in your browser: https://oooubiooo.itch.io/weird-gp

▶ Video: https://www.youtube.com/watch?v=zEkKrWFAQ9s

## Repository layout

| Folder | What's inside |
|---|---|
| [`lab/`](lab/README.md) | Building and training the machines (Python): a garage that turns 3D models into jointed machines, PPO training on MuJoCo / MuJoCo Warp, and the trained policies (`runs/`) |
| [`game/desktop/`](game/desktop/README.md) | The game (Unreal Engine 5.8, C++). Physics and policy inference run in a Python sidecar on the `lab` environment |
| [`game/web/`](game/web/README.md) | Browser prototype: the same machines and policies on MuJoCo WebAssembly + three.js, no server and no Python |
| [`docs/`](docs/README.md) | Design document, handoff notes, research notes |
| [`CREDITS.md`](CREDITS.md) | Authors and licenses of the 3D models used |

The folder READMEs and docs are in Japanese.
