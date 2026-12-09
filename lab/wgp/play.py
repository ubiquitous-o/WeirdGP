"""Drive a trained machine yourself:  uv run python -m wgp.play stapler

handoff.md (1): the cheapest way to learn whether indirect control is fun. The policy is
the one the NPC driver uses; you replace the driver. You never steer the joints, you
only say "go that way, this fast" and the machine does what it learned.

Gamepad (XInput, Windows):  left stick = direction (relative to the camera),
  right trigger = speed (fully pressed = flat out), right stick = turn the camera,
  A = flat out, Back/View = respawn at the start line.
Keyboard fallback:  arrow keys = direction, Shift = flat out, Enter = respawn.
The mouse still works as in the MuJoCo viewer (drag to orbit, scroll to zoom).

Each session writes runs/<machine>/play/<time>.csv (commands and positions) and prints
lap times, so the feel can be compared between policies.
"""
from __future__ import annotations

import argparse
import ctypes
import math
import sys
import time
from datetime import datetime
from pathlib import Path

import mujoco
import mujoco.viewer
import numpy as np

from .arcade import Runner
from .body import load_body
from .course import Oval
from .env import CRUISE_RANGE, DT
from .ppo import NumpyPolicy

from .runs import RUNS, resolve
STICK_DEADZONE = 0.2
CAM_TURN_RATE = 120.0  # degrees per second at full right stick


# -- input ------------------------------------------------------------------------------
class Pad:
    """One input sample. stick: (x right, y up) in -1..1, speed: 0..1."""

    def __init__(self, stick=(0.0, 0.0), speed=0.0, cam_x=0.0, boost=False, respawn=False):
        self.stick, self.speed, self.cam_x = stick, speed, cam_x
        self.boost, self.respawn = boost, respawn


class _XInputState(ctypes.Structure):
    _fields_ = [("dwPacketNumber", ctypes.c_uint32), ("wButtons", ctypes.c_uint16),
                ("bLeftTrigger", ctypes.c_uint8), ("bRightTrigger", ctypes.c_uint8),
                ("sThumbLX", ctypes.c_int16), ("sThumbLY", ctypes.c_int16),
                ("sThumbRX", ctypes.c_int16), ("sThumbRY", ctypes.c_int16)]


class WindowsInput:
    """First connected XInput gamepad, else the keyboard (read globally, so keep the
    viewer focused only to avoid typing into other windows)."""

    BTN_A, BTN_BACK = 0x1000, 0x0020
    VK_LEFT, VK_UP, VK_RIGHT, VK_DOWN, VK_SHIFT, VK_RETURN = 0x25, 0x26, 0x27, 0x28, 0x10, 0x0D

    def __init__(self):
        self.xinput = None
        for dll in ("xinput1_4", "xinput1_3", "xinput9_1_0"):
            try:
                self.xinput = getattr(ctypes.windll, dll)
                break
            except OSError:
                continue
        self.user32 = ctypes.windll.user32
        self.pad_index = None

    def _find_pad(self) -> int | None:
        if self.xinput is None:
            return None
        st = _XInputState()
        for i in range(4):
            if self.xinput.XInputGetState(i, ctypes.byref(st)) == 0:
                return i
        return None

    def describe(self) -> str:
        self.pad_index = self._find_pad()
        return f"gamepad #{self.pad_index}" if self.pad_index is not None else "keyboard"

    def read(self) -> Pad:
        now = time.perf_counter()
        if self.pad_index is None and now - getattr(self, "_last_scan", 0.0) > 1.0:
            self._last_scan = now  # a pad plugged in mid-session is picked up within 1 s
            self.pad_index = self._find_pad()
            if self.pad_index is not None:
                print(f"gamepad #{self.pad_index} connected", flush=True)
        if self.pad_index is not None:
            st = _XInputState()
            if self.xinput.XInputGetState(self.pad_index, ctypes.byref(st)) == 0:
                lx, ly = st.sThumbLX / 32767.0, st.sThumbLY / 32767.0
                mag = math.hypot(lx, ly)
                stick = (0.0, 0.0) if mag < STICK_DEADZONE else (lx / mag, ly / mag)
                rx = st.sThumbRX / 32767.0
                return Pad(stick, st.bRightTrigger / 255.0, 0.0 if abs(rx) < STICK_DEADZONE else rx,
                           bool(st.wButtons & self.BTN_A), bool(st.wButtons & self.BTN_BACK))
            self.pad_index = None  # unplugged: fall back to the keyboard
        down = lambda vk: bool(self.user32.GetAsyncKeyState(vk) & 0x8000)  # noqa: E731
        x = down(self.VK_RIGHT) - down(self.VK_LEFT)
        y = down(self.VK_UP) - down(self.VK_DOWN)
        mag = math.hypot(x, y)
        stick = (0.0, 0.0) if mag == 0 else (x / mag, y / mag)
        return Pad(stick, 0.9 if mag else 0.0, 0.0, down(self.VK_SHIFT), down(self.VK_RETURN))


class ScriptedInput:
    """For tests without a person: hold the stick so the machine circles the course."""

    def __init__(self, driver):
        self.driver = driver

    def describe(self) -> str:
        return "scripted"

    def read(self) -> Pad:
        return self.driver()


# -- game loop --------------------------------------------------------------------------
class Session:
    """In arcade mode (policy trained with --mode arcade) the game decides the speed:
    game_speed is the top speed the trigger maps to, and the assist force makes the
    machine actually go that fast while the policy steps in time with it."""

    def __init__(self, name: str, policy_path: str | None = None,
                 game_speed: float | None = None):
        body = load_body(name)
        self.name = name
        self.bl = body["train"]["body_length"]
        self.oval = Oval(self.bl)
        ppath = policy_path or str(resolve(name) / "policy.npz")
        self.runner = Runner(body, NumpyPolicy(ppath), ppath, self.oval.markers())
        self.spec, self.model, self.data = self.runner.spec, self.runner.model, self.runner.data
        self.arcade = self.runner.mode == "arcade"
        # The policy was trained up to spec.speed_max; the game may choose less.
        self.game_speed = min(game_speed or self.spec.speed_max, self.spec.speed_max)
        self.cam_azimuth = 90.0  # set properly in respawn()
        self.laps: list[float] = []
        self.log: list[tuple] = []
        self.t = 0.0
        self.respawn()

    def respawn(self) -> None:
        d, oval = self.data, self.oval
        mujoco.mj_resetData(self.model, d)
        start, ahead = oval.point(0.0), oval.point(0.01)
        yaw = math.atan2(*(ahead - start)[::-1])
        d.qpos[0:2] = start
        d.qpos[2] = self.spec.spawn_height
        d.qpos[3:7] = [math.cos(yaw / 2), 0, 0, math.sin(yaw / 2)]
        mujoco.mj_forward(self.model, d)
        self.runner.reset_state()
        self.cmd = np.zeros(2)
        self.progress, self.last_s = 0.0, 0.0
        self.lap_start = self.t
        self.cam_azimuth = math.degrees(yaw)

    def command(self, pad: Pad) -> np.ndarray:
        """Stick is relative to the camera: up = where the camera looks."""
        a = math.radians(self.cam_azimuth)
        fwd, right = np.array([math.cos(a), math.sin(a)]), np.array([math.sin(a), -math.cos(a)])
        direction = pad.stick[1] * fwd + pad.stick[0] * right
        if self.arcade:  # the game's speed; boost = the game's top speed
            return (1.0 if pad.boost else pad.speed) * self.game_speed * direction
        if pad.boost or pad.speed > 0.98:
            frac = 1.0  # flat out (see env.CRUISE_RANGE): as fast as the body allows
        else:
            frac = CRUISE_RANGE[1] * pad.speed
        return frac * self.spec.speed_max * direction

    @property
    def v_ema(self) -> np.ndarray:
        return self.runner.v_ema

    def step(self, pad: Pad) -> None:
        d = self.data
        self.cam_azimuth -= pad.cam_x * CAM_TURN_RATE * DT
        self.cmd = self.command(pad)
        self.runner.step(self.cmd)
        self.t += DT

        s, self.dev = self.oval.nearest(d.qpos[0:2])
        delta = (s - self.last_s + self.oval.length / 2) % self.oval.length - self.oval.length / 2
        self.progress += delta
        self.last_s = s
        if self.progress >= self.oval.length:
            lap = self.t - self.lap_start
            self.laps.append(lap)
            print(f"lap {len(self.laps)}: {lap:.2f} s", flush=True)
            self.progress -= self.oval.length
            self.lap_start = self.t
        self.log.append((round(self.t, 3), *np.round(d.qpos[0:3], 4), *np.round(self.cmd, 4),
                         round(float(np.linalg.norm(self.v_ema)), 4), round(self.dev / self.bl, 3)))

    def hud(self) -> tuple[str, str]:
        vmax = self.spec.speed_max
        off = self.dev > self.oval.half_width
        best = f"{min(self.laps):.2f} s" if self.laps else "-"
        left = "\n".join(["lap time", "best", "laps", "progress", "command", "speed", "",
                          "stick / arrows", "trigger / -", "A / Shift", "Back / Enter"])
        right = "\n".join([
            f"{self.t - self.lap_start:.1f} s", best, str(len(self.laps)),
            f"{100 * self.progress / self.oval.length:.0f} %" + ("   OFF COURSE" if off else ""),
            f"{np.linalg.norm(self.cmd) / vmax:.0%} of max",
            f"{np.linalg.norm(self.v_ema) / vmax:.0%} of max", "",
            "direction", "speed", "boost", "respawn"])
        return left, right

    def save_log(self) -> Path:
        out = RUNS / self.name / "play"
        out.mkdir(parents=True, exist_ok=True)
        path = out / f"{datetime.now():%Y%m%d-%H%M%S}.csv"
        lines = ["t,x,y,z,cmd_x,cmd_y,speed,dev_bl"] + [",".join(map(str, r)) for r in self.log]
        lines.append("# laps: " + " ".join(f"{x:.2f}" for x in self.laps))
        path.write_text("\n".join(lines) + "\n")
        return path


def _draw_arrows(scn: mujoco.MjvScene, sess: Session) -> None:
    """Command (yellow) and actual velocity (cyan) as arrows above the machine."""
    scn.ngeom = 0
    p = sess.data.qpos[0:3].copy()
    p[2] = sess.bl * 0.9
    scale = 2.5 * sess.bl / sess.spec.speed_max
    for vec, rgba in ((sess.cmd, (1.0, 0.85, 0.1, 1.0)), (sess.v_ema, (0.1, 0.8, 1.0, 1.0))):
        if np.linalg.norm(vec) < 1e-4 or scn.ngeom >= scn.maxgeom:
            continue
        g = scn.geoms[scn.ngeom]
        mujoco.mjv_initGeom(g, mujoco.mjtGeom.mjGEOM_ARROW, np.zeros(3), np.zeros(3),
                            np.zeros(9), np.array(rgba, dtype=np.float32))
        mujoco.mjv_connector(g, mujoco.mjtGeom.mjGEOM_ARROW, 0.06 * sess.bl, p,
                             p + np.array([*vec * scale, 0.0]))
        scn.ngeom += 1


def play(name: str, policy_path: str | None = None, game_speed: float | None = None) -> None:
    if sys.platform != "win32":
        raise SystemExit("input is Windows-only for now (XInput / keyboard); "
                         "on macOS the viewer also needs mjpython")
    sess = Session(name, policy_path, game_speed)
    inp = WindowsInput()
    mode = f"arcade, game speed {sess.game_speed:.2f} m/s" if sess.arcade else "stoic"
    print(f"{name} ({mode}): input = {inp.describe()}. Close the window to quit.", flush=True)
    with mujoco.viewer.launch_passive(sess.model, sess.data, show_left_ui=False,
                                      show_right_ui=False) as viewer:
        viewer.cam.distance = 9 * sess.bl
        viewer.cam.elevation = -30
        viewer.cam.azimuth = sess.cam_azimuth
        next_tick = time.perf_counter()
        was_respawn = False
        while viewer.is_running():
            pad = inp.read()
            with viewer.lock():
                # The mouse can orbit the camera too: read it back before using it.
                sess.cam_azimuth = viewer.cam.azimuth
                if pad.respawn and not was_respawn:
                    sess.respawn()
                was_respawn = pad.respawn
                sess.step(pad)
                viewer.cam.azimuth = sess.cam_azimuth
                viewer.cam.lookat[:] = [sess.data.qpos[0], sess.data.qpos[1], 0.4 * sess.bl]
                _draw_arrows(viewer.user_scn, sess)
                viewer.set_texts((mujoco.mjtFontScale.mjFONTSCALE_150,
                                  mujoco.mjtGridPos.mjGRID_TOPLEFT, *sess.hud()))
            viewer.sync()
            next_tick += DT
            delay = next_tick - time.perf_counter()
            if delay > 0:
                time.sleep(delay)
            else:
                next_tick = time.perf_counter()  # fell behind: do not try to catch up
    print(f"log: {sess.save_log()}  physics rollbacks: {sess.runner.guard.events}")
    if sess.laps:
        print("laps: " + ", ".join(f"{x:.2f}" for x in sess.laps) + f"  best {min(sess.laps):.2f}")


def dry_run(name: str, seconds: float, policy_path: str | None = None,
            game_speed: float | None = None) -> dict:
    """No window, no person: a scripted 'player' pushes the stick toward the course
    ahead, through the same camera-relative mapping a person would use."""
    sess = Session(name, policy_path, game_speed)
    trigger = 0.7 if sess.arcade else 0.7 / CRUISE_RANGE[1]

    def driver() -> Pad:
        pos = sess.data.qpos[0:2]
        s, _ = sess.oval.nearest(pos)
        target = sess.oval.point(s + 3 * sess.bl)
        w = target - pos
        a = math.radians(sess.cam_azimuth)
        fwd, right = np.array([math.cos(a), math.sin(a)]), np.array([math.sin(a), -math.cos(a)])
        stick = np.array([w @ right, w @ fwd])
        stick /= max(np.linalg.norm(stick), 1e-9)
        return Pad((float(stick[0]), float(stick[1])), trigger, cam_x=0.3)

    inp = ScriptedInput(driver)
    for _ in range(int(seconds / DT)):
        sess.step(inp.read())
    log = sess.save_log()
    max_dev = max(r[-1] for r in sess.log)
    return {"laps": [round(x, 2) for x in sess.laps], "max_dev_bl": max_dev,
            "progress": round(sess.progress / sess.oval.length, 3), "log": str(log),
            "mode": sess.runner.mode, "rollbacks": sess.runner.guard.events,
            "mean_speed": round(float(np.mean([r[6] for r in sess.log[int(2 / DT):]])), 3)}


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("machine")
    p.add_argument("--policy")
    p.add_argument("--dry-run", type=float, metavar="SECONDS",
                   help="no window: scripted player, for testing")
    p.add_argument("--game-speed", type=float, metavar="MPS",
                   help="arcade: top speed set by the game (default: arcade.speed_max)")
    a = p.parse_args()
    if a.dry_run:
        print(dry_run(a.machine, a.dry_run, a.policy, a.game_speed))
    else:
        play(a.machine, a.policy, a.game_speed)
