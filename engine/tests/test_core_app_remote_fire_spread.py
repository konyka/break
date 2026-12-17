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


def trace_fields(trace, event_name):
    match = re.search(r"event=" + re.escape(event_name) + r" ([\s\S]*?)(?:\nCOREAPPTRACE |\Z)",
                      trace)
    if not match:
        fail("missing " + event_name)
    return dict(pair.split("=", 1) for pair in match.group(1).split())


def spread_random(state):
    state = (state + 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF
    z = state
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
    z ^= z >> 31
    return state, (z >> 40) / 16777215.0 - 0.5


def apply_spread(direction, spread_degrees, rx, rz):
    magnitude = length(direction)
    vx, vy, vz = direction[0] / magnitude, -direction[2] / magnitude, direction[1] / magnitude
    m00, m01, m10, m11, m21, m22 = 1.0, 0.0, 0.0, 0.0, vz, 0.0
    planar = math.sqrt(vx * vx + vy * vy)
    if planar > 0.0001:
        m00, m01 = vy / planar, vx
        m10, m11 = -vx / planar, vy
        m22 = planar
    ay = math.asin(0.0)
    if abs(abs(ay) - math.pi * 0.5) < 0.01:
        ax, az = 0.0, math.atan2(-m01, m11)
    else:
        ax, az = math.atan2(m21, m22), math.atan2(m10, m00)
    radians = math.radians(spread_degrees)
    ax += rx * radians
    az += rz * radians
    sx, cx, sy, cy, sz, cz = (math.sin(ax), math.cos(ax), math.sin(ay),
                              math.cos(ay), math.sin(az), math.cos(az))
    c0 = sy * cz * sx - cx * sz
    c1 = sy * sz * sx + cx * cz
    c2 = cy * sx
    return normalize([c0, c2, -c1])


def check_sequence(server, production):
    actual = trace_fields(production, "network_client_stats")
    required = {
        "errors": "0", "projectile_spawned": "2", "projectile_retired": "2",
        "projectile_active": "0", "projectile_initializations": "1",
        "projectile_rebaselines": "0", "combat_shots": "2",
        "combat_damage_events": "2", "combat_death_events": "0",
        "combat_revive_events": "0", "combat_duplicates": "0",
        "combat_event_highwater": "7", "combat_target": "4294967298",
        "combat_health_level": "1", "combat_health": "86", "combat_dead": "0",
        "combat_health_valid": "1", "aspect_health": "86", "aspect_flags": "0",
        "aspect_health_valid": "1", "combat_aspect_converged": "1",
        "fire_edges": "2", "fire_requests_sent": "2", "fire_shot_acks": "2",
        "fire_timeouts": "0", "fire_pending": "0", "fire_quit_requested": "1",
    }
    for name, expected in required.items():
        if actual.get(name) != expected:
            fail("sequence %s=%r, expected %s" % (name, actual.get(name), expected))
    damage = [(int(match.group(1)), int(match.group(2))) for match in re.finditer(
        r"event=network_client_combat kind=damage event_id=[0-9]+ level=1"
        r" transaction=([0-9]+) source=4294967297 target=4294967298 weapon=1"
        r" health=(-?[0-9]+) dead=0 valid=1\n", production)]
    if damage != [(1, 93), (2, 86)]:
        fail("sequence DAMAGE records are %r" % damage)
    server_stats = (
        "event=network_combat_stats accepted=2 rejected=0 duplicates=0 events_sent=4"
        " send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2"
        " projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0"
        " projectile_events_sent=4 projectile_send_failed=0")
    if server_stats not in server:
        fail("incorrect two-shot authoritative server stats")
    expected_events = [
        "event=network_client_projectile kind=spawn event_id=1 projectile=1 level=1 active=1",
        "event=network_client_combat kind=shot event_id=2 level=1 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0",
        "event=network_client_combat kind=damage event_id=3 level=1 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1",
        "event=network_client_projectile kind=retire event_id=4 projectile=1 level=1 active=0",
        "event=network_client_projectile kind=spawn event_id=5 projectile=2 level=1 active=1",
        "event=network_client_combat kind=shot event_id=6 level=1 transaction=2 source=4294967297 target=0 weapon=1 health=93 dead=0 valid=1",
        "event=network_client_combat kind=damage event_id=7 level=1 transaction=2 source=4294967297 target=4294967298 weapon=1 health=86 dead=0 valid=1",
        "event=network_client_projectile kind=retire event_id=8 projectile=2 level=1 active=0",
    ]
    previous = -1
    for expected_event in expected_events:
        event_at = production.find(expected_event)
        if event_at < 0 or event_at <= previous:
            fail("missing or out-of-order event: " + expected_event)
        previous = event_at

    sends = re.findall(
        r"event=network_client_fire phase=send sequence=([0-9]+) level=1 view_tick=[0-9]+"
        r" origin=" + VEC + " direction=" + VEC + " max_distance=" + NUMBER + "\n",
        production)
    if len(sends) != 2:
        fail("expected two traced BRCF requests, got %d" % len(sends))
    launches = [(int(match.group(1)), int(match.group(2))) for match in re.finditer(
        r"event=network_projectile_launch tick=([0-9]+) count=([0-9]+)\n", server)]
    if [count for _, count in launches] != [1, 2]:
        fail("expected cumulative launch counts 1 and 2, got %r" % launches)
    if launches[1][0] <= launches[0][0] + 1:
        fail("the two shots need an intervening idle tick: %r" % launches)
    launch_shots = [(int(match.group(1)), int(match.group(2)), int(match.group(3)))
                    for match in re.finditer(
        r"event=network_projectile_launch_shot tick=([0-9]+) projectile=([0-9]+)"
        r" transaction=([0-9]+)\n", server)]
    expected_shots = [(launches[0][0], 1, 1), (launches[1][0], 2, 2)]
    if launch_shots != expected_shots:
        fail("launch shot identities %r do not match %r" % (launch_shots, expected_shots))
    users = {}
    for match in re.finditer(
            r"event=user tick=([0-9]+) generation=1 x=" + NUMBER + " y=" + NUMBER +
            " z=" + NUMBER + "\n", server):
        users[int(match.group(1))] = [float(match.group(i)) for i in (2, 3, 4)]

    for tick in range(31, 1501):
        if tick not in users:
            fail("fixture missing User tick %d" % tick)
        y, z = users[tick][1], users[tick][2]
        if not abs(y) <= 0.001 or not 2.4 <= z <= 2.6:
            fail("fixture User left envelope at tick %d: y=%s z=%s" % (tick, y, z))

    state = 394
    view = math.radians(72.0)
    expected_view = [math.sin(view), 0.0, math.cos(view)]
    for index, send in enumerate(sends):
        if int(send[0]) != index + 1:
            fail("BRCF sequence %s is not %d" % (send[0], index + 1))
        values = [float(value) for value in send[1:]]
        origin, direction, max_distance = values[0:3], values[3:6], values[6]
        if any(abs(direction[i] - expected_view[i]) > 1e-5 for i in range(3)):
            fail("shot %d direction %r does not match the integrated view" % (index + 1, direction))
        if max_distance != 2000.0:
            fail("shot %d max_distance %g is not 2000" % (index + 1, max_distance))
        claim = [origin[i] + direction[i] * max_distance for i in range(3)]
        tick = launches[index][0]
        if tick not in users or tick - 1 not in users:
            fail("shot %d launch tick %d lacks User history" % (index + 1, tick))
        spawn = re.search(
            r"event=network_client_projectile_geometry event_id=" + str(1 + index * 4) +
            r" projectile=" + str(index + 1) + r" level=1 position=" + VEC + " direction=" + VEC +
            r" inherited=" + VEC + "\n", production)
        if not spawn:
            fail("missing SPAWN geometry for projectile %d" % (index + 1))
        position, spawn_direction, inherited = vec(spawn, 1), vec(spawn, 4), vec(spawn, 7)
        if length(sub([users[tick][0], users[tick][1] + EYE_HEIGHT, users[tick][2]],
                      position)) > 1e-4:
            fail("shot %d start %r does not match the launch eye" % (index + 1, position))
        velocity = [x / FIXED_DT for x in sub(users[tick], users[tick - 1])]
        speed = length(velocity)
        if speed <= 1.0:
            fail("shot %d speed %g is too small to exercise speed spread" % (index + 1, speed))
        base = 1.5 if index == 0 else 1.5 + 0.8 - FIXED_DT * 1.5 / 1.25
        spread = base + 1.5 * speed
        state, rx = spread_random(state)
        state, rz = spread_random(state)
        ax = math.radians(rx * spread)
        az = math.radians(rz * spread)
        expected = math.degrees(math.acos(math.cos(ax) * math.cos(az)))
        expected_direction = apply_spread(normalize(sub(claim, position)), spread, rx, rz)
        if any(abs(spawn_direction[i] - expected_direction[i]) > 1e-5 for i in range(3)):
            fail("shot %d direction %r does not match signed rotation %r" %
                 (index + 1, spawn_direction, expected_direction))
        deviation = angle_deg(spawn_direction, sub(claim, position))
        scale = max(0.0, dot(normalize(velocity), normalize(spawn_direction)))
        expected_inherited = [v * scale for v in velocity]
        inherited_error = length(sub(inherited, expected_inherited))
        print("remote_fire_sequence shot=%d tick=%d base=%.6g deviation=%.6g expected=%.6g"
              " inherited_error=%.3g" % (index + 1, tick, base, deviation, expected, inherited_error))
        if abs(deviation - expected) > 0.02:
            fail("shot %d deviation %g does not match seeded spread %g" %
                 (index + 1, deviation, expected))
        if inherited_error > speed * 1e-3 + 1e-5:
            fail("shot %d inherited velocity %r differs from %r" %
                 (index + 1, inherited, expected_inherited))
    print("remote fire sequence: second shot uses the updated spread and next seed pair")


def main():
    args = sys.argv[1:]
    sequence = "--sequence" in args
    in_air = "--in-air" in args
    crouch = "--crouch" in args
    if in_air and crouch:
        fail("--crouch and --in-air are mutually exclusive")
    args = [a for a in args if a not in ("--in-air", "--crouch", "--sequence")]
    if len(args) != 2:
        fail("usage: server.trace production.trace [--in-air|--crouch|--sequence]")
    server = open(args[0], encoding="utf-8").read()
    production = open(args[1], encoding="utf-8").read()
    if sequence:
        check_sequence(server, production)
        return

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
