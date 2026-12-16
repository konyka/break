#!/usr/bin/env python3
"""Check the production remote fire SPAWN against the server spread rotation.

The server runs --combat-weapon-spread with seed 394. The production client
traces its BRCF request and the SPAWN geometry it received; the server traces
the User position per tick. The SPAWN must start at the server eye of some
tick, leave the server-eye-to-claim line by the seeded spread rotation at
min 1.5 plus speed_m 1.5 times the User speed, and carry the inherited
velocity v * max(0, dot(v_hat, dir)).

With --in-air the server User jumps before the shot: the SPAWN tick and the
three ticks before it must be off the ground, and the spread is multiplied by
the CSingle spread_jump_m default 1.5.
"""
import math
import re
import sys

FIXED_DT = 16666667e-9
EYE_HEIGHT = 0.25
OFFSET_X = 0.118484
OFFSET_Z = 0.040987
NUMBER = r"(-?[0-9.]+(?:e[-+]?[0-9]+)?|-?inf|nan)"
VEC = NUMBER + "," + NUMBER + "," + NUMBER


def vec(match, first):
    return [float(match.group(first + i)) for i in range(3)]


def sub(a, b):
    return [a[i] - b[i] for i in range(3)]


def dot(a, b):
    return sum(a[i] * b[i] for i in range(3))


def length(a):
    return math.sqrt(dot(a, a))


def normalize(a):
    n = length(a)
    return [a[i] / n for i in range(3)]


def angle_deg(a, b):
    return math.degrees(math.acos(max(-1.0, min(1.0, dot(normalize(a), normalize(b))))))


def fail(message):
    print("remote fire spread: " + message)
    sys.exit(1)


def main():
    args = sys.argv[1:]
    in_air = "--in-air" in args
    crouch = "--crouch" in args
    if in_air and crouch:
        fail("--crouch and --in-air are mutually exclusive")
    args = [a for a in args if a != "--in-air" and a != "--crouch"]
    if len(args) != 2:
        fail("usage: server.trace production.trace [--in-air|--crouch]")
    server = open(args[0], encoding="utf-8").read()
    production = open(args[1], encoding="utf-8").read()

    sends = re.findall(
        r"event=network_client_fire phase=send sequence=1 level=1 view_tick=[0-9]+"
        r" origin=" + VEC + " direction=" + VEC + " max_distance=" + NUMBER + "\n",
        production)
    if len(sends) != 1:
        fail("expected one traced BRCF request with geometry, got %d" % len(sends))
    send = [float(x) for x in sends[0]]
    origin, direction, max_distance = send[0:3], send[3:6], send[6]
    view_radians = math.radians(72.0)
    pitch_radians = math.radians(-19.0) if in_air else 0.0
    expected_direction = [math.sin(view_radians) * math.cos(pitch_radians),
                          math.sin(pitch_radians),
                          math.cos(view_radians) * math.cos(pitch_radians)]
    if any(abs(direction[i] - expected_direction[i]) > 1e-5 for i in range(3)):
        fail("BRCF direction %r does not match the integrated view" % direction)
    if max_distance != 2000.0:
        fail("BRCF max_distance %g is not WEAPON_HIT_RANGE 2000" % max_distance)
    claim = [origin[i] + direction[i] * max_distance for i in range(3)]

    spawn = re.search(
        r"event=network_client_projectile_geometry event_id=1 projectile=1 level=1"
        r" position=" + VEC + " direction=" + VEC + " inherited=" + VEC + "\n",
        production)
    if not spawn:
        fail("missing SPAWN geometry for projectile 1")
    position, spawn_direction, inherited = vec(spawn, 1), vec(spawn, 4), vec(spawn, 7)

    users = {}
    for match in re.finditer(
            r"event=user tick=([0-9]+) generation=1 x=" + NUMBER + " y=" + NUMBER +
            " z=" + NUMBER + "\n", server):
        users[int(match.group(1))] = [float(match.group(i)) for i in (2, 3, 4)]
    launch = re.search(r"event=network_projectile_launch tick=([0-9]+) count=1\n", server)
    if not launch:
        fail("missing authoritative projectile launch tick")
    tick = int(launch.group(1))
    if tick not in users or tick - 1 not in users:
        fail("projectile launch tick %d lacks User history" % tick)
    if length(sub([users[tick][0], users[tick][1] + EYE_HEIGHT, users[tick][2]], position)) > 1e-4:
        fail("SPAWN start %r does not match server eye at launch tick %d" % (position, tick))
    velocity = [x / FIXED_DT for x in sub(users[tick], users[tick - 1])]
    speed = length(velocity)

    ground = users[min(users)][1] if users else 0.0
    airborne = [users.get(t, [0, ground, 0])[1] > ground + 1e-3 for t in range(tick - 3, tick + 1)]
    if in_air and not all(airborne):
        fail("SPAWN tick %d is not three ticks into the air: %r" % (tick, airborne))
    if not in_air and any(airborne):
        fail("SPAWN tick %d is in the air on a ground-only run" % tick)
    multiplier = 1.5 if in_air else (0.85 if crouch else 1.0)
    spread = (1.5 + 1.5 * speed) * multiplier
    ax = math.radians(OFFSET_X * spread)
    az = math.radians(OFFSET_Z * spread)
    expected = math.degrees(math.acos(math.cos(ax) * math.cos(az)))
    deviation = angle_deg(spawn_direction, sub(claim, position))
    client_deviation = angle_deg(spawn_direction, direction)

    scale = max(0.0, dot(normalize(velocity), normalize(spawn_direction))) if speed > 0.1 else 0.0
    expected_inherited = [v * scale for v in velocity]
    inherited_error = length(sub(inherited, expected_inherited))

    print("remote_fire_spread tick=%d in_air=%d crouch=%d speed=%.6g deviation=%.6g expected=%.6g"
          " client_deviation=%.6g inherited_error=%.3g"
          % (tick, int(in_air), int(crouch), speed, deviation, expected, client_deviation, inherited_error))
    if speed <= 1.0:
        fail("User speed %g is too small to exercise the speed term" % speed)
    if abs(deviation - expected) > 0.02:
        fail("SPAWN deviation %g does not match the seeded spread %g" % (deviation, expected))
    if inherited_error > speed * 1e-3 + 1e-5:
        fail("inherited velocity %r differs from %r" % (inherited, expected_inherited))
    print("remote fire spread matches the server spread rotation")


if __name__ == "__main__":
    main()
