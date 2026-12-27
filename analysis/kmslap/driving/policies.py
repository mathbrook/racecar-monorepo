"""VCU-side policies the drive loop applies on top of the driver: when to open the
DRS wing, and how to regen."""
import math
from dataclasses import dataclass, field

from kmslap.car.params import Car

@dataclass
class DrsPolicy:
    """When to open the wing, from signals the VCU has: speed, lateral g, steering
    wheel angle, pedal, brake. Open when fast, nearly straight and on the gas; close
    on the brake, when the driver turns in (steering leads lateral g, so this closes
    before the corner loads up), or when lateral g builds. Called by drive() at the
    driver rate.

    min_speed: m/s (the old calc_drag notebook opened above 20 m/s).
    max_lateral: m/s^2; above this the car needs the downforce.
    max_steering_wheel: rad; close when the driver steers more than this.
    min_pedal: open only while accelerating or holding speed.
    travel_time: s for the actuator to go fully open or closed.
    """
    # defaults from kmslap.strategy on the Michigan 2026 endurance line (placeholder
    # downforce): open from 8 m/s, close past 20 deg of steering; a lateral g limit
    # never helped once steering closes the wing
    min_speed: float = 8.0
    max_lateral: float = 0.9 * 9.81
    max_steering_wheel: float = math.radians(20)
    min_pedal: float = 0.05
    travel_time: float = 0.2

    def __call__(self, obs, pedal, brake, steering_wheel) -> float:
        open_ = (obs["vx"] > self.min_speed and abs(obs["ay"]) < self.max_lateral
                 and abs(steering_wheel) < self.max_steering_wheel
                 and pedal >= self.min_pedal and brake == 0)
        return 1.0 if open_ else 0.0


@dataclass
class RegenPolicy:
    """Regen strategy in the VCU (rear wheels only: it's the motor). Passing one to
    drive() turns regen on; without one the car never regens.

    The VCU commands negative motor torque:
      lift_torque           Nm at the motor with the pedal up: the bottom of the pedal
                            map (one-pedal style), torque rising linearly from
                            -lift_torque at pedal 0 to +peak at full pedal, so there's no
                            switch to chatter on. 0 = coast, today's map.
      brake_fraction        brake blending: regen at the rear wheels as this fraction of
                            the friction brake torque (front + rear pressure sensors
                            give it), on top of it (the hydraulics aren't by-wire)
      max_rear_brake_share  blending is capped so rear friction + regen stays at most
                            this share of all braking: regen is rear-only and shifts the
                            effective bias rearward (rear lock-up, spins)
      max_torque            Nm, the inverter's regen limit (it also respects current
                            limits; the model applies the pack's charge limits)
      regen_travel          the brake pedal's first travel that's regen only, without
                            the hydraulics (FSAE T.3.2.4: up to 0.9): regen rising to
                            max_torque (hub cars: every motor's torque) over it, the
                            hydraulics over the rest, regen staying on. 0 = none: the
                            pedal is all hydraulic. Rear-only regen (the EMRAX alone)
                            brakes the rear axle only over that travel, so it's an
                            option there
      slip_control          regen traction control (the EMRAX: hub cars' controller has
                            its own): regen backs off as a rear wheel's slip goes past
                            slip_target, to none slip_band beyond it (wheel speeds
                            against the VectorNav's), filtered by slip_tau
    Below Car.regen_min_speed there's no regen, fading in up to regen_fade_speed (in
    the vehicle model).

    blend="first": the driverless car's braking (#557, big-sim's stack and VCU,
    firmware/vcu/docs/regen.md "Driverless"), on the hub cars. The brake asked for
    (brake x max_brake_torque at the wheels) goes to the hub motors first, each axle its
    hydraulic bias's share; the VCU's bounds (hub_regen): each motor its torque curve at
    its speed, the speed fade, the BMS's continuous charge limit (the cells'
    continuous rating, and no more than holds them at v_cell_max) at the VCU's 0.90
    regen efficiency, the fade to 595 V (EV.3.3.2), the rear no more than the bias's
    share; and the hydraulics the rest of the brake, less what the motors gave last
    step (hydraulic_after). The motors' and inverters' losses generating are the
    model's (the hub motor's efficiency map, from DTI's F-MOT data, both ways). On
    rwd_emrax (#580) the EMRAX alone regenerates, at the rear: the stack asks it for
    rear_axle_share of the brake, so the rear's share of all the braking (its hydraulics
    and the regen) stays under its ideal at the deceleration less 0.05 (rear_share_max;
    none past 0.59 g), the VCU bounds it the same way (rear_regen)
    and the hydraulics take the rest (hydraulic_after_rear).
    """
    lift_torque: float = 0.0
    brake_fraction: float = 0.0
    max_rear_brake_share: float = 0.55
    max_torque: float = 230.0
    regen_travel: float = 0.0
    slip_control: bool = False
    slip_target: float = 0.08
    slip_band: float = 0.06
    slip_tau: float = 0.02
    blend: str = "add"
    # the VCU's regen bounds (firmware/vcu include/parameters.hpp): its regen efficiency
    # estimate, and the DC bus voltage regen fades out over (EV.3.3.2)
    vcu_regen_eff: float = 0.90
    bus_v_fade: tuple = (585.0, 595.0)
    _k: float = field(default=1.0, init=False, repr=False)

    def slip_scale(self, slip: float, dt: float) -> float:
        """The share of the regen torque kept at this wheel slip (the rear's most
        negative), filtered; 1 without slip control."""
        if not self.slip_control:
            return 1.0
        target = min(max(1 - (-slip - self.slip_target) / self.slip_band, 0.0), 1.0)
        self._k += min(dt / self.slip_tau, 1.0) * (target - self._k)
        return self._k

    def hydraulic(self, brake: float) -> float:
        """The hydraulic brakes' share of their full pressure at brake pedal travel 0..1."""
        if self.regen_travel <= 0:
            return brake
        return max(brake - self.regen_travel, 0.0) / (1 - self.regen_travel)

    def travel_fraction(self, brake: float) -> float:
        """The regen asked for by the pedal's regen travel, as a fraction of the most."""
        return min(brake / self.regen_travel, 1.0) if self.regen_travel > 0 else 0.0

    def pedal_torque(self, pedal: float, peak: float) -> float:
        """The pedal map with regen at its bottom (Nm at the motor, + drive)."""
        return pedal * (peak + self.lift_torque) - self.lift_torque

    def blend_torque(self, brake: float, car: Car) -> float:
        """Brake blending regen magnitude (Nm, motor side) for brake pedal 0..1."""
        friction = self.hydraulic(brake) * car.max_brake_torque
        rear = friction * (1 - car.brake_bias_front)
        blend = self.brake_fraction * friction
        if friction > 0:
            s = self.max_rear_brake_share
            blend = min(blend, max(0.0, (s * friction - rear) / (1 - s)))
        # wheel torque -> motor torque through the final drive (regen side of the chain)
        return blend * car.driveline_eff / car.final_drive + self.travel_fraction(brake) * self.max_torque


WHEEL_ORDER = ("fl", "fr", "rl", "rr")


def hub_regen(policy: RegenPolicy, brake: float, car: Car, hub, wheel_rads, vx: float,
              v_oc: float, r_pack: float, bus_v: float, pack) -> tuple:
    """blend="first" (#557): each hub motor's regen (N m at the motor, <= 0; fl fr rl rr) for
    brake pedal 0..1, the stack's ask bounded as the VCU bounds it. hub: kmslap's HubMotor;
    wheel_rads: each wheel's speed; v_oc, r_pack, bus_v: the pack's now; pack: its limits."""
    has = (car.hub_front, car.hub_front, car.hub_rear, car.hub_rear)
    if brake <= 0 or not any(has):
        return (0.0, 0.0, 0.0, 0.0)
    asked = brake * car.max_brake_torque
    axle = (asked * car.brake_bias_front, asked * (1 - car.brake_bias_front))
    fade = min(max((vx - car.regen_min_speed) / max(car.regen_fade_speed - car.regen_min_speed, 1e-6), 0.0), 1.0)
    rpm = [abs(w) * car.hub_ratio * 60 / (2 * math.pi) for w in wheel_rads]
    m = [0.0] * 4
    for i in range(4):
        if has[i]:
            ask = axle[i // 2] / 2 * car.hub_gear_eff / car.hub_ratio * fade
            m[i] = min(ask, float(hub.max_torque(rpm[i])))
    # the BMS's continuous charge limit, into the pack at the VCU's efficiency estimate
    ccl = min(pack.max_charge_current, max((pack.series * pack.v_cell_max - v_oc) / max(r_pack, 1e-9), 0.0))
    elec = sum(m[i] * rpm[i] * 2 * math.pi / 60 for i in range(4)) * policy.vcu_regen_eff
    scale = min(1.0, ccl * v_oc / elec) if elec > 0 else 1.0
    lo, hi = policy.bus_v_fade
    scale *= min(max((hi - bus_v) / (hi - lo), 0.0), 1.0)
    m = [x * scale for x in m]
    # the rear's share no more than the hydraulics'
    b = car.brake_bias_front
    front, rear = m[0] + m[1], m[2] + m[3]
    if rear > front * (1 - b) / b:
        k = front * (1 - b) / b / rear
        m[2] *= k
        m[3] *= k
    return tuple(-x for x in m)


REAR_SHARE_MARGIN = 0.05     # the VCU's REGEN_REAR_SHARE_MARGIN
G = 9.81


def rear_share_max(car: Car, decel: float) -> float:
    """rwd_emrax (#580): the rear's most share of all the braking decelerating at decel (m/s^2):
    the ideal, (1 - front_weight) - cg_height / wheelbase x a / g (both axles at their grip
    together, no aero), less REAR_SHARE_MARGIN (firmware/vcu car_model::ideal_rear_share)."""
    return (1 - car.front_weight) - car.cg_height / car.wheelbase * max(decel, 0.0) / G - REAR_SHARE_MARGIN


def rear_axle_share(policy: RegenPolicy, car: Car, wheels_nm: float) -> float:
    """blend="first" on rwd_emrax: the EMRAX's regen as a share of a brake of wheels_nm (N m at
    the wheels), (s - (1 - b)) / b with s the rear's most share at the deceleration that brake
    gives (wheels_nm / (mass x tire_radius)), so with the hydraulics at bias b taking the rest the
    rear's share of all the braking is s (firmware/vcu docs/regen.md, "rwd_emrax"; 0 past 0.59 g,
    where the bias alone is there)."""
    b = car.brake_bias_front
    s = rear_share_max(car, wheels_nm / (car.mass * car.tire_radius))
    return max((s - (1 - b)) / b, 0.0) if 0 < b < 1 else 0.0


def rear_regen(policy: RegenPolicy, brake: float, car: Car, motor, motor_rpm: float, vx: float,
               v_oc: float, r_pack: float, bus_v: float, pack, hydraulic_nm: float,
               decel: float) -> float:
    """blend="first" (#580) on rwd_emrax: the EMRAX's regen (N m at the motor, <= 0) for brake
    pedal 0..1, the stack's ask (rear_axle_share of the brake) bounded as the VCU bounds it
    (Drivetrain::command_regen): forward only, the speed fade, the inverter's regen limit and the
    motor's curve at its speed, the BMS's continuous charge limit (at most the Cascadia's 60 A) at
    the VCU's 0.90 regen efficiency, the fade to 595 V, and the rear-only balance against the
    hydraulics now (hydraulic_nm at the wheels, at the bias) at the measured deceleration (decel,
    m/s^2): the rear's share at most rear_share_max. motor: the MotorMap."""
    if brake <= 0 or motor_rpm <= 50:
        return 0.0
    wheels = brake * car.max_brake_torque
    asked = wheels * rear_axle_share(policy, car, wheels)                      # at the wheels
    fade = min(max((vx - car.regen_min_speed) / max(car.regen_fade_speed - car.regen_min_speed, 1e-6), 0.0), 1.0)
    rpm = abs(motor_rpm)
    m = asked * car.driveline_eff / car.final_drive * fade
    m = min(m, policy.max_torque, float(motor.max_torque(rpm, bus_v)))
    ccl = min(pack.max_charge_current, max((pack.series * pack.v_cell_max - v_oc) / max(r_pack, 1e-9), 0.0),
              CASCADIA_CHARGE_LIMIT_A)
    elec = m * rpm * 2 * math.pi / 60 * policy.vcu_regen_eff
    scale = min(1.0, ccl * v_oc / elec) if elec > 0 else 1.0
    lo, hi = policy.bus_v_fade
    scale *= min(max((hi - bus_v) / (hi - lo), 0.0), 1.0)
    m *= scale
    b, s = car.brake_bias_front, rear_share_max(car, decel)
    h = max(hydraulic_nm, 0.0)
    room = max((s * h - (1 - b) * h) / (1 - s), 0.0) if 0 < s < 1 else 0.0
    m = min(m, room * car.driveline_eff / car.final_drive)
    return -m


CASCADIA_CHARGE_LIMIT_A = 60.0   # the VCU's INVERTER_CHARGE_LIMIT, the Cascadia's 0x202


def hydraulic_after_rear(brake: float, car: Car, motor_torque: float) -> float:
    """blend="first" on rwd_emrax: the hydraulics' share of full pressure for brake pedal 0..1,
    less the EMRAX's delivered regen (motor_torque, N m, - regen) at the wheels through the chain."""
    if brake <= 0:
        return 0.0
    regen = max(-motor_torque, 0.0) * car.final_drive / car.driveline_eff
    return max(brake * car.max_brake_torque - regen, 0.0) / car.max_brake_torque


def hydraulic_after(brake: float, car: Car, hub_torques) -> float:
    """blend="first": the hydraulics' share of full pressure for brake pedal 0..1, less the
    regen the hub motors gave (hub_torques: each motor's delivered N m, - regen), at the
    wheels through the gearbox the other way."""
    if brake <= 0:
        return 0.0
    regen = sum(-t for t in hub_torques if t < 0) * car.hub_ratio / car.hub_gear_eff
    return max(brake * car.max_brake_torque - regen, 0.0) / car.max_brake_torque
