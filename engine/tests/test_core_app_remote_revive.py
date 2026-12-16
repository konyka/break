#!/usr/bin/env python3
"""Verify production-server revival through the formal remote client."""

import re
import sys


def fail(message):
    print("remote revive: " + message)
    sys.exit(1)


def fields(trace, event_name):
    match = re.search(r"event=" + re.escape(event_name) + r" ([\s\S]*?)(?:\nCOREAPPTRACE |\Z)",
                      trace)
    if not match:
        fail("missing " + event_name)
    return dict(pair.split("=", 1) for pair in match.group(1).split())


def main():
    if len(sys.argv) != 3:
        fail("usage: server.trace production.trace")
    with open(sys.argv[1], encoding="utf-8") as source:
        server = source.read()
    with open(sys.argv[2], encoding="utf-8") as source:
        production = source.read()
    actual = fields(production, "network_client_stats")
    required = {
        "errors": "0", "projectile_spawned": "15", "projectile_retired": "15",
        "projectile_active": "0", "projectile_initializations": "1",
        "projectile_rebaselines": "0", "combat_shots": "15",
        "combat_damage_events": "15", "combat_death_events": "1",
        "combat_revive_events": "1", "combat_duplicates": "0",
        "combat_event_highwater": "62", "combat_target": "4294967298",
        "combat_health_level": "1", "combat_health": "100", "combat_dead": "0",
        "combat_health_valid": "1", "aspect_health": "100", "aspect_flags": "0",
        "aspect_health_valid": "1", "combat_aspect_converged": "1",
        "fire_edges": "15", "fire_requests_sent": "15", "fire_shot_acks": "15",
        "fire_timeouts": "0", "fire_pending": "0", "fire_quit_requested": "1",
    }
    for name, expected in required.items():
        if actual.get(name) != expected:
            fail("%s=%r, expected %s" % (name, actual.get(name), expected))

    event_pattern = re.compile(
        r"event=network_client_combat kind=(damage|death|revive) event_id=([0-9]+)"
        r" level=1 transaction=([0-9]+) source=4294967297 target=4294967298"
        r" weapon=([01]) health=(-?[0-9]+) dead=([01]) valid=1\n")
    events = []
    snapshot = None
    death_snapshot = None
    revive_snapshot = None
    for line in production.splitlines(True):
        world = re.search(r"event=network_client_world level=1 tick=([0-9]+)", line)
        if world:
            snapshot = int(world.group(1))
            if revive_snapshot is None and any(event[0] == "revive" for event in events):
                revive_snapshot = snapshot
        match = event_pattern.search(line)
        if not match:
            continue
        kind, event_id, transaction, weapon, health, dead = match.groups()
        event = (kind, int(event_id), int(transaction), int(weapon), int(health), int(dead))
        events.append(event)
        if kind == "death" and death_snapshot is None:
            death_snapshot = snapshot
    damage = [event for event in events if event[0] == "damage"]
    if len(damage) != 15:
        fail("expected 15 DAMAGE events, got %d" % len(damage))
    for expected_transaction, event in enumerate(damage, 1):
        if event[2] != expected_transaction or event[3] != 1 or \
                event[4] != 100 - 7 * expected_transaction or event[5] != 0:
            fail("unexpected DAMAGE event %r at transaction %d" % (event, expected_transaction))
    non_damage = [event for event in events if event[0] != "damage"]
    if len(non_damage) != 2 or non_damage[0][0] != "death" or non_damage[1][0] != "revive":
        fail("expected DEATH followed by REVIVE, got %r" % non_damage)
    death, revive = non_damage
    if death[2:] != (15, 1, -5, 1):
        fail("unexpected DEATH %r" % (death,))
    if revive[2:] != (16, 0, 100, 0):
        fail("unexpected REVIVE %r" % (revive,))
    if death_snapshot is None or revive_snapshot is None or revive_snapshot - death_snapshot < 150:
        fail("revive snapshots %r -> %r do not span at least 150 ticks" %
             (death_snapshot, revive_snapshot))

    server_stats = (
        "event=network_combat_stats accepted=15 rejected=0 duplicates=0 events_sent=32"
        " send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=15"
        " projectile_impacts=15 projectile_blocked=0 projectile_expired=0 projectile_errors=0"
        " projectile_events_sent=30 projectile_send_failed=0")
    if server_stats not in server:
        fail("incorrect authoritative server stats")
    print("remote revive: 15 hits, one death, same-level revive and live convergence passed")


if __name__ == "__main__":
    main()
