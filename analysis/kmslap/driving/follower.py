"""Simulated drivers. A driver is called at its own rate with what it can see of the
car and returns (throttle pedal 0..1, brake pedal 0..1, steering wheel angle rad, + left):

    driver(t, obs) -> (pedal, brake, steering_wheel)

obs: X, Y, psi, vx, vy, r, ax, ay (world position / heading, body velocities).
"""
import math
from dataclasses import dataclass, field

import numpy as np

from kmslap.car.params import Car
from kmslap.driving.paths import Path


def _tire_loads(car: Car, v: float) -> tuple[float, float]:
    """N on a front and a rear tire, static weight + the downforce at v (m/s)."""
    down = 0.5 * car.rho * v ** 2 * car.cla
    lr = car.front_weight * car.wheelbase
    return ((car.mass * 9.81 * lr / car.wheelbase + down * car.aero_front) / 2,
            (car.mass * 9.81 * (car.wheelbase - lr) / car.wheelbase + down * (1 - car.aero_front)) / 2)


def _lateral_curve(tire, fz: float):
    """(slip angles rad, Fy N) of a free-rolling tire at load fz, 0-15 deg."""
    import casadi as ca
    alphas = np.radians(np.linspace(0.0, 15.0, 61))
    fy = np.array([abs(float(tire.symbolic_fxy(ca.DM(0.0), ca.DM(a), ca.DM(fz), tire.scale)[1])) for a in alphas])
    return alphas, fy


def cornering_stiffness(car: Car, tire=None, v: float = 15.0, frac: float = 0.0) -> tuple[float, float]:
    """(front, rear) N/rad per tire at speed v (its downforce): the slope of the lateral
    force curve where the tire makes `frac` of its peak force (0: from 0 to 1 deg). Near
    the peak the curve flattens, so a car near its limit answers steer and slip much less
    than its small-slip stiffness says (floored at a tenth of it)."""
    from kmslap.car.tire import default_tire
    tire = tire or default_tire()
    out = []
    for fz in _tire_loads(car, v):
        a, fy = _lateral_curve(tire, fz)
        lin = fy[4] / a[4]                                       # 0-1 deg
        if frac <= 0:
            out.append(lin)
            continue
        j = min(int(np.searchsorted(fy[:int(np.argmax(fy)) + 1], frac * fy.max())), len(a) - 2)
        out.append(max((fy[j + 1] - fy[j]) / (a[j + 1] - a[j]), 0.1 * lin))
    return out[0], out[1]


def steady_state_feedforward(car: Car, k, v, tire=None):
    """(steer at the road wheels rad, body slip rad, yaw rate rad/s) holding the car on
    curvature k (1/m) at speed v (m/s), arrays: the single-track model on the tires' own
    lateral curves (no load transfer), each axle at the slip angle that makes its share of
    m v^2 k. Steer L k + a_f - a_r, body slip lr k - a_r: past kinematic by the understeer.
    Past an axle's peak it holds the peak's slip angle."""
    from kmslap.car.tire import default_tire
    tire = tire or default_tire()
    k, v = np.asarray(k, float), np.asarray(v, float)
    lr = car.front_weight * car.wheelbase                       # CG to the rear axle
    speeds = np.arange(0.0, max(float(v.max()), 1.0) + 1.0)     # the curves every 1 m/s
    curves = [[_lateral_curve(tire, fz) for fz in _tire_loads(car, s)] for s in speeds]
    slip = np.zeros((2, len(k)))
    for n, (kn, vn) in enumerate(zip(k, v)):
        for axle, share in ((0, lr / car.wheelbase), (1, 1 - lr / car.wheelbase)):
            a, fy = curves[min(int(round(vn)), len(speeds) - 1)][axle]
            peak = int(np.argmax(fy)) + 1
            slip[axle, n] = math.copysign(np.interp(car.mass * vn ** 2 * abs(kn) * share / 2, fy[:peak], a[:peak]), kn)
    return car.wheelbase * k + slip[0] - slip[1], lr * k - slip[1], v * k


def peak_lateral_accel(car: Car, tire=None, v: float = 15.0) -> float:
    """m/s^2 the four tires' peak lateral forces give (no load transfer)."""
    from kmslap.car.tire import default_tire
    tire = tire or default_tire()
    return 2 * sum(_lateral_curve(tire, fz)[1].max() for fz in _tire_loads(car, v)) / car.mass


def power_limited_accel(car: Car, a_max: float, peak_torque: float | None = None):
    """m/s^2 at speed v (a function): the car pulls at most a_max, within the motor's peak
    torque (the EMRAX datasheet's, PEAK_TORQUE) and the VCU's power cap, torque <= power
    limit x motor_eff / motor speed (firmware/vcu power_loop.hpp), through the chain, less
    drag and rolling. Hub-motor cars: a_max (their power is shared out by the torque split).
    A profile built with it doesn't ask for speeds the cap keeps the car from."""
    if car.hub_front or car.hub_rear:
        return lambda v: a_max
    from kmslap.car.powertrain import PEAK_TORQUE
    peak = PEAK_TORQUE["228HV"] if peak_torque is None else peak_torque

    def accel(v: float) -> float:
        v = max(float(v), 0.1)
        omega = v / car.tire_radius * car.final_drive
        t = min(peak, car.power_limit * car.motor_eff / omega)
        force = t * car.final_drive * car.driveline_eff / car.tire_radius
        drag = 0.5 * car.rho * car.cda * v * v + car.crr * car.mass * 9.81
        return min(a_max, (force - drag) / car.mass)
    return accel


def lateral_lqr_gains(car: Car, speeds, fracs=(0.0,), q=(1.0 / 0.1 ** 2, 0.0, 1.0 / 0.05 ** 2, 0.0),
                      r: float = 1.0 / 0.05 ** 2, tire=None) -> np.ndarray:
    """LQR gains on the path error model of a linear single-track car (Rajamani, Vehicle
    Dynamics and Control, 2nd ed., sec. 2.5: states lateral error, its rate, heading error,
    its rate; input road wheel angle), [speed, frac, state]: the model's cornering
    stiffness at each speed is the tires' where they make `frac` of their peak force
    (cornering_stiffness), so the gains follow the tires' saturation. The unconstrained,
    infinite horizon MPC: every error is weighed against the steer it costs (q / r,
    Bryson's rule: 1 / the acceptable value squared)."""
    from scipy.linalg import solve_continuous_are
    m, iz = car.mass, car.yaw_inertia
    lr = car.front_weight * car.wheelbase
    lf = car.wheelbase - lr
    # the tire curves vary slowly with speed (downforce): a few, interpolated
    v_grid = np.linspace(min(speeds), max(speeds), 5)
    stiff = np.array([[cornering_stiffness(car, tire, v, f) for f in fracs] for v in v_grid])
    gains = np.zeros((len(speeds), len(fracs), 4))
    for i, v in enumerate(speeds):
        for j in range(len(fracs)):
            cf, cr = (float(np.interp(v, v_grid, stiff[:, j, c])) for c in range(2))
            a = np.array([[0, 1, 0, 0],
                          [0, -2 * (cf + cr) / (m * v), 2 * (cf + cr) / m, 2 * (-cf * lf + cr * lr) / (m * v)],
                          [0, 0, 0, 1],
                          [0, -2 * (cf * lf - cr * lr) / (iz * v), 2 * (cf * lf - cr * lr) / iz,
                           -2 * (cf * lf ** 2 + cr * lr ** 2) / (iz * v)]])
            b = np.array([[0], [2 * cf / m], [0], [2 * cf * lf / iz]])
            p = solve_continuous_are(a, b, np.diag(q), np.array([[r]]))
            gains[i, j] = (b.T @ p).ravel() / r
    return gains


@dataclass
class ScriptedDriver:
    """Open loop: pedal(t), brake(t), steering_wheel(t)."""
    pedal: object = lambda t: 1.0
    brake: object = lambda t: 0.0
    steering_wheel: object = lambda t: 0.0
    done: bool = False

    def __call__(self, t, obs):
        return self.pedal(t), self.brake(t), self.steering_wheel(t)


@dataclass
class PathFollower:
    """Path tracking steering; speed control to a target speed.

    Steering: road wheel angle = wheelbase * path curvature (feedforward, previewed)
    minus feedback on lateral offset (with a slow integral for the steady offset
    understeer leaves), heading error, and yaw rate vs the path's. The yaw rate term
    damps the car near the limit; pure pursuit, without it, set up yaw oscillations
    that spun the car well inside its grip.

    Speed: the target profile's own acceleration (v dv/ds, so braking zones start on
    time) plus a PI on speed error give an acceleration (within accel_max /
    brake_max), turned into pedal / brake by feedforward from the car's mass, drag
    and gearing. Like a driver, it lifts when the rear slides (rear axle slip angle
    past slide_lift; not body slip, which is large in a tight slow corner without any
    sliding), which is the only traction control it has.

    speed: target speed per path point, or a constant (m/s).
    laps: on a closed path, finish (`done`) after this many laps from the start
        point; an open path finishes at its end. `laps_done` counts them.
    coast_time: lift-and-coast. When the speed target drops within this many
        seconds ahead (a braking zone coming), lift off instead of holding speed;
        brakes still come on when needed. 0 = no coasting.
    """
    path: Path
    speed: object
    car: Car = field(default_factory=Car)
    steer_preview: float = 0.15      # s of travel for the curvature feedforward
    # rad of road wheel per m off the path. 0.08 spun the car at speed: stiff lateral
    # correction set up weaving that grew through fast direction changes (0.04 holds
    # every line at every pace tried, within ~0.1 s of 0.08's lap where both hold)
    k_lateral: float = 0.04
    k_lateral_i: float = 0.05        # rad per (m * s)
    k_heading: float = 0.6           # rad per rad
    k_yaw: float = 0.06              # rad per rad/s of yaw rate error
    speed_preview: float = 0.3       # s: aim for the lowest target speed this far ahead
    max_steering_wheel: float = math.radians(120)
    # lateral feedback: "pid" (the gains above) or "lqr", speed-scheduled LQR on the path
    # errors and their rates (lateral_lqr_gains; lqr_q / lqr_r its weights, None: its
    # defaults), with the same feedforward and lateral integral
    lateral: str = "pid"
    lqr_q: tuple | None = None
    lqr_r: float | None = None
    speed_kp: float = 2.0            # m/s^2 asked per m/s of speed error
    # integral, only where the target is steady (|profile accel| < 0.5 m/s^2): it
    # takes up cornering drag the feedforward doesn't model, without winding up
    # through braking zones (which left the car slow into every corner)
    speed_ki: float = 1.0            # m/s^2 per (m/s * s)
    accel_max: float = 6.0           # m/s^2
    brake_max: float = 16.0          # m/s^2
    peak_torque: float = 240.0       # Nm at full pedal (the VCU pedal map: MAX_TORQUE_LIMIT_NM; the EMRAX itself makes 230)
    slide_lift: tuple = (math.radians(7), math.radians(12))   # rear slip angle: start lifting, fully off
    laps: int | None = None
    coast_time: float = 0.0
    # a planned trajectory's (models/mintime_dt): road wheel angle, body slip and yaw
    # rate per path point. Steer feedforward instead of wheelbase * curvature, and the
    # heading / yaw rate feedback relative to the plan's body slip and yaw rate, so the
    # driver doesn't steer out the slip the line is driven with. None: kinematic.
    steer_ff: np.ndarray | None = None
    beta_ff: np.ndarray | None = None
    yaw_ff: np.ndarray | None = None
    # brake feel with regen blending: braking torque per unit pedal is this much more
    # than the friction brakes' (a driver adapts to the pedal). 0 = no blending.
    brake_regen_fraction: float = 0.0
    # a brake pedal whose first travel is regen only (RegenPolicy.regen_travel): braking
    # on regen first, the hydraulics for the rest. regen_wheel_torque: N m at the wheels
    # the end of that travel asks for; regen_power: W at the wheels the pack takes
    # (0: no limit), so the regen there is less at speed
    regen_travel: float = 0.0
    regen_wheel_torque: float = 0.0
    regen_power: float = 0.0
    # pedal map with regen at its bottom (RegenPolicy.lift_torque, Nm): the driver's
    # feedforward inverts it. 0 = the plain map.
    pedal_regen_torque: float = 0.0
    done: bool = False
    laps_done: int = 0
    lap_times: list = field(default_factory=list)   # t at each start/finish crossing
    _i: int = 0
    _integral: float = 0.0
    _lat_integral: float = 0.0
    _t_last: float | None = None
    plan_ff: tuple | None = None     # the plan's (steer, yaw rate) here, None without a plan

    @classmethod
    def for_plan(cls, plan, car: Car = None, **kw) -> "PathFollower":
        """Follow a models/mintime_dt plan: its line and speeds, with its steer, body
        slip and yaw rate as feedforward (the steer and body slip re-trimmed to the car's
        own tires: the plan's are for its tires scaled to its grip). With the plan's
        steer the feedback is only a correction, so it can be stiffer (and the steer
        isn't previewed: the plan's steer already leads its path); these gains tracked
        the Michigan 2026 plan best (to ~0.25 m median, no penalties).

        A car with hub motors: the pedal asks for a fraction of all its motors' torque
        (vcu/torque_control), so the pedal feedforward is scaled to it, and the
        acceleration is allowed up to the plan's (front drive accelerates harder)."""
        car = car or Car()
        opts = dict(steer_ff=plan.steer_full, beta_ff=plan.beta_full, yaw_ff=plan.yaw_ff,
                    steer_preview=0.0, k_lateral=0.08, k_heading=1.0)
        if car.hub_front or car.hub_rear:
            from kmslap.car.drivetrain import HubMotor
            n_hub = 2 * car.hub_front + 2 * car.hub_rear
            wheel = (n_hub * HubMotor(car.hub_motor).peak_torque * car.hub_ratio * car.hub_gear_eff
                     + (cls.peak_torque * car.final_drive * car.driveline_eff if car.central_drive else 0.0))
            opts.update(peak_torque=wheel / (car.final_drive * car.driveline_eff),
                        accel_max=max(cls.accel_max, float(np.max(plan.u["ax"]))))
        return cls(plan.line, speed=plan.v, car=car, **{**opts, **kw})

    def __post_init__(self):
        n = len(self.path.s)
        self._v_target = (np.full(n, float(self.speed)) if np.isscalar(self.speed)
                          else np.asarray(self.speed, float))
        v = self._v_target
        nxt = np.roll(v, -1) if self.path.closed else np.append(v[1:], v[-1])
        ds = np.diff(self.path.s, append=self.path.s[0] + self.path.length if self.path.closed
                     else self.path.s[-1] + 1.0)
        self._a_target = (nxt ** 2 - v ** 2) / (2 * np.maximum(ds, 1e-6))
        if self.lateral == "lqr":
            self._lqr_v = np.linspace(3.0, 40.0, 38)
            self._lqr_f = np.array([0.0, 0.3, 0.5, 0.7, 0.8, 0.9])
            w = {k: val for k, val in (("q", self.lqr_q), ("r", self.lqr_r)) if val is not None}
            self._lqr_k = lateral_lqr_gains(self.car, self._lqr_v, self._lqr_f, **w)
            self._ay_peak = np.array([peak_lateral_accel(self.car, v=v) for v in self._lqr_v[::6]])
        elif self.lateral != "pid":
            raise ValueError(f"lateral {self.lateral!r}: pid or lqr")

    def __call__(self, t, obs):
        p = self.path
        X, Y, psi, vx = obs["X"], obs["Y"], obs["psi"], obs["vx"]
        # nearest point, searching forward from the last one
        n = len(p.s)
        idx = (self._i + np.arange(200)) % n if p.closed else np.arange(self._i, min(self._i + 200, n))
        new = int(idx[np.argmin(np.hypot(p.x[idx] - X, p.y[idx] - Y))])
        if p.closed and new < self._i - n // 2:
            self.laps_done += 1
            self.lap_times.append(t)
            if self.laps is not None and self.laps_done >= self.laps:
                self.done = True
        self._i = new
        if not p.closed and self._i >= n - 2:
            self.done = True
        dt = 0.0 if self._t_last is None else t - self._t_last
        self._t_last = t
        i = self._i
        h = p.heading[i]
        e_lat = -math.sin(h) * (X - p.x[i]) + math.cos(h) * (Y - p.y[i])    # + left of the line
        # the plan's feedforward is for its own speed: at another speed the same path
        # takes the yaw rate v k, and the steer and body slip beyond the kinematic
        # (L k, l_r k) scale with the lateral acceleration, v^2 (steady-state bicycle).
        # Unscaled, the car turns tighter than the plan and clips the apex cones
        ratio = min(max(vx / max(float(self._v_target[i]), 1.0), 0.0), 1.5)
        slip = ratio ** 2
        lr = self.car.front_weight * self.car.wheelbase
        if self.beta_ff is not None:
            beta = lr * p.k[i] + (self.beta_ff[i] - lr * p.k[i]) * slip
            h = h - beta                                     # the body's planned heading
        e_head = (psi - h + math.pi) % (2 * math.pi) - math.pi
        j = p.ahead(i, self.steer_preview * vx)
        kin = self.car.wheelbase * p.k[j]
        delta_ff = kin if self.steer_ff is None else kin + (self.steer_ff[j] - kin) * slip
        yaw_ref = vx * p.k[i] if self.yaw_ff is None else self.yaw_ff[i] * ratio
        if self.yaw_ff is not None and self.steer_ff is not None:       # for the torque vectoring
            self.plan_ff = (delta_ff, yaw_ref)
        if self.lateral == "lqr":
            # the errors' rates: the velocity's angle to the path, the yaw rate's to the plan's
            beta_now = math.atan2(obs["vy"], max(vx, 0.5))
            e_lat_rate = math.hypot(vx, obs["vy"]) * math.sin(psi + beta_now - p.heading[i])
            # gains for how near the tires are to their peak (the lateral acceleration's
            # fraction of what they can give at this speed)
            frac = min(abs(obs["ay"]) / np.interp(vx, self._lqr_v[::6], self._ay_peak), self._lqr_f[-1])
            k = [np.interp(frac, self._lqr_f, [np.interp(vx, self._lqr_v, self._lqr_k[:, j, c])
                                               for j in range(len(self._lqr_f))]) for c in range(4)]
            fb = (k[0] * e_lat + k[1] * e_lat_rate + k[2] * e_head + k[3] * (obs["r"] - yaw_ref)
                  + self._lat_integral)
        else:
            fb = (self.k_lateral * e_lat + self.k_heading * e_head
                  + self.k_yaw * (obs["r"] - yaw_ref) + self._lat_integral)
        delta = delta_ff - fb
        sw = delta * self.car.steer_ratio
        if abs(sw) < self.max_steering_wheel:              # anti-windup
            self._lat_integral += self.k_lateral_i * e_lat * dt
        sw = max(-self.max_steering_wheel, min(self.max_steering_wheel, sw))
        window = p.span(i, p.ahead(i, self.speed_preview * vx))
        target = float(self._v_target[window].min())
        a_ff = float(self._a_target[window[-1]])
        err = target - vx
        a_des = a_ff + self.speed_kp * err + self._integral
        if abs(a_ff) < 0.5 and -self.brake_max < a_des < self.accel_max:
            self._integral = min(max(self._integral + self.speed_ki * err * dt, -2.0), 4.0)
        a_des = min(max(a_ff + self.speed_kp * err + self._integral, -self.brake_max), self.accel_max)

        c = self.car
        resist = c.drag(vx) + c.crr * c.total_load(vx)
        force = c.mass * a_des + resist
        motor = force * c.tire_radius / (c.final_drive * c.driveline_eff)
        lift = self.pedal_regen_torque
        pedal = max(0.0, (motor + lift) / (self.peak_torque + lift))
        brake_t = -force * c.tire_radius
        if self.regen_travel > 0 and brake_t > 0:
            avail = self.regen_wheel_torque
            if self.regen_power > 0:
                avail = min(avail, self.regen_power * c.tire_radius / max(vx, 1.0))
            if brake_t <= avail:
                brake = self.regen_travel * brake_t / self.regen_wheel_torque
            else:                                        # past the regen travel: all of it, + hydraulics
                brake = self.regen_travel + (1 - self.regen_travel) * (brake_t - avail) / c.max_brake_torque
        else:
            brake = max(0.0, brake_t / (c.max_brake_torque * (1 + self.brake_regen_fraction)))
        lr = c.front_weight * c.wheelbase
        rear_slip = abs(math.atan2(obs["vy"] - obs["r"] * lr, max(vx, 0.5)))
        lo, hi = self.slide_lift
        pedal *= min(1.0, max(0.0, (hi - rear_slip) / (hi - lo)))
        if self.coast_time > 0:
            ahead = self._v_target[p.span(i, p.ahead(i, self.coast_time * vx))]
            if ahead.min() < min(target, vx) - 0.5:
                pedal = 0.0
        return min(pedal, 1.0), min(brake, 1.0), sw
