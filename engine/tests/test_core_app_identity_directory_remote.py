#!/usr/bin/env python3
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import signal
import struct
import subprocess
import time


IDENTITIES = {
    "a": "6465766963653061",
    "b": "6465766963653062",
    "c": "6465766963653063",
    "d": "6465766963653064",
}
PSKS = {
    "a": "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0",
    "b": "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff",
    "c": "102132435465768798a9bacbdcedfe0f102132435465768798a9bacbdcedfe0f",
    "d": "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100",
}
PROCESS_TIMEOUT = 30.0
CHILDREN = []
HOLD_FILES = set()
ARGS = None
WORK_DIR = None
CERT_DIR = None
STORAGE = None
ASSET_DIR = Path(__file__).resolve().parents[1] / "assets" / "core_app"


class Child:
    def __init__(self, name, process, output):
        self.name = name
        self.process = process
        self.output = output
        self.paused = False


def start(name, command, env=None):
    output = open(WORK_DIR / f"{name}.log", "wb")
    try:
        process = subprocess.Popen(
            [str(part) for part in command],
            cwd=WORK_DIR,
            env=env,
            stdin=subprocess.DEVNULL,
            stdout=output,
            stderr=subprocess.STDOUT,
        )
    except BaseException:
        output.close()
        raise
    child = Child(name, process, output)
    CHILDREN.append(child)
    return child


def wait_for(description, condition, timeout=15.0, children=()):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if condition():
            return
        for child in children:
            result = child.process.poll()
            if result is not None:
                raise RuntimeError(
                    f"{child.name} exited {result} while waiting for {description}"
                )
        time.sleep(0.05)
    if condition():
        return
    raise TimeoutError(f"timed out waiting for {description}")


def wait_process(child, expected=0, timeout=PROCESS_TIMEOUT):
    wait_for(f"{child.name} exit", lambda: child.process.poll() is not None, timeout)
    result = child.process.poll()
    if result != expected:
        raise RuntimeError(f"{child.name} exited {result}, expected {expected}")


def pause_process(child):
    if child.process.poll() is not None:
        raise RuntimeError(f"{child.name} exited before the recovery pause")
    child.process.send_signal(signal.SIGSTOP)
    child.paused = True


def resume_process(child):
    if child.paused:
        child.process.send_signal(signal.SIGCONT)
        child.paused = False


def terminate_process(child, expected=0):
    process = child.process
    resume_process(child)
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=5)
    if process.returncode != expected:
        raise RuntimeError(f"{child.name} exited {process.returncode}, expected {expected}")


def cleanup():
    for child in CHILDREN:
        resume_process(child)
    for hold in HOLD_FILES:
        try:
            hold.touch()
        except OSError:
            pass
    for child in reversed(CHILDREN):
        if child.process.poll() is None:
            child.process.terminate()
            try:
                child.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                child.process.kill()
                child.process.wait(timeout=5)
        child.output.close()


def read_port(path):
    try:
        value = int(path.read_text(encoding="ascii").strip())
    except (OSError, ValueError):
        return None
    return value if 1 <= value <= 65535 else None


def wait_port(child, path, expected=None):
    def ready():
        port = read_port(path)
        return port is not None and (expected is None or port == expected)

    wait_for(f"{child.name} port file", ready, children=(child,))
    return read_port(path)


def start_directory(name, port=None, initialize=False, crash=False, journal=False):
    executable = ARGS.directory
    if crash or journal:
        executable = executable.with_name(executable.name + "_test")
    port_file = WORK_DIR / f"{name}.port"
    command = [
        executable,
        "--bind",
        f"127.0.0.1:{port or 0}",
        "--tls-cert",
        CERT_DIR / "server.pem",
        "--tls-key",
        CERT_DIR / "server.key",
        "--tls-client-ca",
        CERT_DIR / "ca.pem",
        "--storage",
        STORAGE,
        "--port-file",
        port_file,
    ]
    if initialize:
        command.append("--initialize")
    if crash or journal:
        command.extend(["--test-request-journal", WORK_DIR / f"{name}.journal"])
    if crash:
        command.append("--test-crash-after-commit")
    child = start(name, command)
    actual_port = wait_port(child, port_file, port)
    return child, actual_port, port_file


def core_arguments(name, directory_port, poll_ms=1, frames=10000):
    command = [
        ARGS.core_app,
        "--render=record",
        "--audio=record",
        "--assets",
        ASSET_DIR,
        "--fixed-step",
        "--scenario",
        WORK_DIR / "held.scenario",
        "--frames",
        str(frames),
        "--trace",
        WORK_DIR / f"{name}.trace",
        "--network",
        "--bind",
        "127.0.0.1:0",
        "--tls-cert",
        CERT_DIR / "server.pem",
        "--tls-key",
        CERT_DIR / "server.key",
        "--keyring-file",
        WORK_DIR / "server.keyring",
        "--port-file",
        WORK_DIR / f"{name}.port",
        "--net-poll-ms",
        str(poll_ms),
        "--world-replication",
        "--prediction",
        "--identity-directory-address",
        "127.0.0.1",
        "--identity-directory-port",
        str(directory_port),
        "--identity-directory-ca",
        CERT_DIR / "ca.pem",
        "--identity-directory-cert",
        CERT_DIR / "client.pem",
        "--identity-directory-key",
        CERT_DIR / "client.key",
    ]
    return command


def start_core(name, directory_port, poll_ms=1):
    child = start(name, core_arguments(name, directory_port, poll_ms))
    wait_port(child, WORK_DIR / f"{name}.port")
    return child


def set_dynamic_expected_slot(child, slot):
    path = WORK_DIR / f"{child.name}.hold.slot"
    temporary = WORK_DIR / f"{child.name}.hold.slot.tmp"
    temporary.write_text(f"{slot}\n", encoding="ascii")
    temporary.replace(path)


def start_client(name, port_file, identity, expected_slot):
    env = os.environ.copy()
    env["CORE_APP_TEST_KEY_ID"] = IDENTITIES[identity]
    env["CORE_APP_TEST_PSK"] = PSKS[identity]
    hold = WORK_DIR / f"{name}.hold"
    HOLD_FILES.add(hold)
    return start(
        name,
        [
            ARGS.net_client,
            port_file,
            WORK_DIR / f"{name}.report",
            "world-slot",
            str(expected_slot),
            hold,
        ],
        env=env,
    )


def check_existing_key_resolve(directory_port_file):
    env = os.environ.copy()
    env["CORE_APP_TEST_KEY_ID"] = IDENTITIES["a"]
    env.pop("CORE_APP_TEST_PSK", None)
    probe = start(
        "directory_existing_a",
        [
            ARGS.net_client,
            directory_port_file,
            WORK_DIR / "directory_existing_a.report",
            "directory-resolve",
            "2",
            "3",
            CERT_DIR / "ca.pem",
            CERT_DIR / "client.pem",
            CERT_DIR / "client.key",
        ],
        env=env,
    )
    wait_process(probe)
    report = (WORK_DIR / "directory_existing_a.report").read_text(encoding="ascii")
    if "directory_resolve slot=2 expected=2 candidate=3 revision=4 resolved=1\n" not in report:
        raise AssertionError("existing-key RESOLVE did not preserve A=2")


def read_report(name, suffix):
    path = WORK_DIR / f"{name}.report{suffix}"
    try:
        text = path.read_text(encoding="ascii")
    except OSError:
        return None
    match = re.fullmatch(r"slot=([0-9]+) identity=([0-9a-f]{16}) packets=([0-9]+)\n", text)
    if match is None:
        return None
    return {
        "slot": int(match.group(1)),
        "identity": match.group(2),
        "packets": int(match.group(3)),
    }


def report_matches(name, suffix, slot, identity, minimum_packets=1):
    report = read_report(name, suffix)
    return (
        report is not None
        and report["slot"] == slot
        and report["identity"] == IDENTITIES[identity]
        and report["packets"] >= minimum_packets
    )


def wait_report(name, suffix, slot, identity, minimum_packets=1, child=None):
    children = (child,) if child is not None else ()
    wait_for(
        f"{name}{suffix} slot={slot} packets>={minimum_packets}",
        lambda: report_matches(name, suffix, slot, identity, minimum_packets),
        children=children,
    )


def expect_report(name, suffix, slot, identity, minimum_packets=1):
    if not report_matches(name, suffix, slot, identity, minimum_packets):
        raise AssertionError(f"unexpected {name}{suffix} report")


def expect_client_ready(child, identity, slot):
    wait_report(child.name, ".initial", slot, identity, child=child)
    wait_report(child.name, ".ready", slot, identity, child=child)


def release_client(child):
    hold = WORK_DIR / f"{child.name}.hold"
    HOLD_FILES.add(hold)
    hold.touch()
    wait_process(child)


def progress_packets(child):
    report = read_report(child.name, ".progress")
    if report is None:
        raise AssertionError(f"{child.name} has no progress report")
    return report["packets"]


def set_progress_enabled(child, enabled):
    control = WORK_DIR / f"{child.name}.hold.progress"
    if enabled:
        control.touch()
    else:
        control.unlink(missing_ok=True)


def wait_progress_increase(child, identity, slot, previous_packets):
    wait_report(
        child.name,
        ".progress",
        slot,
        identity,
        previous_packets + 1,
        child,
    )


def wait_trace(core, event, count=1):
    trace_path = WORK_DIR / f"{core.name}.trace"

    def ready():
        try:
            return trace_path.read_text(encoding="utf-8").count(event) >= count
        except OSError:
            return False

    wait_for(f"{core.name} trace {event} count={count}", ready, children=(core,))


def trace_offset(core):
    return (WORK_DIR / f"{core.name}.trace").stat().st_size


def expect_retry_recovery(core, crash_offset):
    trace_path = WORK_DIR / f"{core.name}.trace"
    resolve_event = "event=identity_directory_remote result=resolve_ok stage=resolve"
    recovered_event = "event=identity_directory_remote result=recovered stage=sync"

    def ordered():
        try:
            text = trace_path.read_text(encoding="utf-8")
        except OSError:
            return False
        suffix = text[crash_offset:]
        resolve = suffix.find(resolve_event)
        recovered = suffix.find(recovered_event)
        if recovered >= 0 and (resolve < 0 or resolve > recovered):
            raise AssertionError(f"{core.name} recovered without a preceding post-crash RESOLVE")
        return resolve >= 0 and recovered > resolve

    wait_for(f"{core.name} post-crash resolve_ok before recovered", ordered, children=(core,))
    text = trace_path.read_text(encoding="utf-8")
    resolve = crash_offset + text[crash_offset:].find(resolve_event)
    recovered = crash_offset + text[crash_offset:].find(recovered_event)
    (WORK_DIR / f"{core.name}.recovery-order").write_text(
        f"resolve_offset={resolve} recovered_offset={recovered}\n",
        encoding="ascii",
    )


def read_request_journal(name):
    path = WORK_DIR / f"{name}.journal"
    if path.stat().st_size > 4096:
        raise AssertionError(f"{name} request journal exceeds the test bound")
    text = path.read_text(encoding="ascii")
    records = []
    for line in text.splitlines(keepends=True):
        match = re.fullmatch(r"resolve ([0-9a-f]{16}) ([0-7])\n", line)
        if match is None:
            raise AssertionError(f"{name} request journal is malformed")
        records.append((match.group(1), int(match.group(2))))
    return records


def wait_capacity_recovery(core):
    trace_path = WORK_DIR / f"{core.name}.trace"
    recovered_event = "event=identity_directory_remote result=recovered stage=sync"

    def ready():
        if read_request_journal("directory_capacity_restart"):
            raise AssertionError("capacity restart repeated the on-wire D RESOLVE")
        try:
            return recovered_event in trace_path.read_text(encoding="utf-8")
        except OSError:
            return False

    wait_for(f"{core.name} capacity restart without another RESOLVE", ready, children=(core,))


def expect_retry_journal(original, retry, identity, candidate):
    expected = [(IDENTITIES[identity], candidate)]
    original_records = read_request_journal(original)
    retry_records = read_request_journal(retry)
    if original_records != expected or retry_records != original_records:
        raise AssertionError(f"{identity} original/retry key+candidate differ")


def read_store():
    text = STORAGE.read_text(encoding="ascii")
    revision_match = re.search(r"^revision ([0-9]+)$", text, re.MULTILINE)
    if revision_match is None:
        raise AssertionError("directory store has no revision")
    records = {}
    for line in text.splitlines():
        match = re.fullmatch(r"([0-9a-f]{16}) ([0-7])", line)
        if match:
            if match.group(1) in records:
                raise AssertionError("directory store contains a duplicate identity")
            records[match.group(1)] = int(match.group(2))
    return int(revision_match.group(1)), records


def expect_store(revision, identities):
    actual_revision, records = read_store()
    if actual_revision != revision:
        raise AssertionError(f"directory revision {actual_revision}, expected {revision}")
    for identity, slot in identities.items():
        if records.get(IDENTITIES[identity]) != slot:
            raise AssertionError(f"directory preference for {identity} is not {slot}")


def expect_store_exact(revision, identities):
    actual_revision, records = read_store()
    expected = {IDENTITIES[identity]: slot for identity, slot in identities.items()}
    if actual_revision != revision or records != expected:
        raise AssertionError(
            f"directory state revision={actual_revision} records={len(records)}, "
            f"expected revision={revision} records={len(expected)}"
        )


def wait_store(revision, identities):
    def ready():
        try:
            actual_revision, records = read_store()
        except (OSError, AssertionError):
            return False
        return actual_revision == revision and all(
            records.get(IDENTITIES[identity]) == slot
            for identity, slot in identities.items()
        )

    wait_for(f"directory revision {revision}", ready)


def expect_port_removed(path):
    if path.exists():
        raise AssertionError(f"process left port file {path.name}")


def remote_stats(trace_path):
    text = trace_path.read_text(encoding="utf-8")
    lines = [
        line
        for line in text.splitlines()
        if " event=network_identity_remote_stats " in line
    ]
    if len(lines) != 1:
        raise AssertionError(f"{trace_path.name} lacks one remote statistics line")
    return {
        key: int(value)
        for key, value in re.findall(r" ([a-z_]+)=([0-9]+)(?= |$)", lines[0])
    }


def expect_remote_trace(core, authenticated, resolves, minimum_pending):
    trace_path = WORK_DIR / f"{core.name}.trace"
    text = trace_path.read_text(encoding="utf-8")
    if "event=network result=listening tls=1 auth=v2" not in text:
        raise AssertionError(f"{core.name} did not exercise TLS + AUTH v2")
    if text.count("event=network_session result=authenticated") != authenticated:
        raise AssertionError(f"{core.name} authenticated an unexpected device count")
    stats = remote_stats(trace_path)
    if stats["resolve_ok"] != resolves or stats["pending"] < minimum_pending:
        raise AssertionError(f"{core.name} remote resolve counts disagree")
    for field in ("capacity_terminal", "content_conflict", "protocol_failed"):
        if stats[field] != 0:
            raise AssertionError(f"{core.name} reported {field}")


def non_network_trace(path):
    result = []
    for line in path.read_text(encoding="utf-8").splitlines():
        match = re.search(r" event=([a-z_]+)", line)
        # event=memory samples process RSS, which differs between runs.
        if match and (match.group(1) == "memory" or
                      re.match(r"(?:network|keyring|identity_directory_remote)",
                               match.group(1))):
            continue
        result.append(line)
    if not result:
        raise AssertionError(f"{path.name} has no non-network trace")
    return result


def run_offline():
    child = start(
        "offline",
        [
            ARGS.core_app,
            "--render=record",
            "--audio=record",
            "--assets",
            ASSET_DIR,
            "--fixed-step",
            "--scenario",
            WORK_DIR / "held.scenario",
            "--frames",
            "10000",
            "--trace",
            WORK_DIR / "offline.trace",
        ],
    )
    wait_process(child, timeout=60)


def prepare_fixture(quit_frame=10000):
    for name in ("ca.pem", "server.pem", "server.key", "client.pem", "client.key"):
        if not (CERT_DIR / name).is_file():
            raise RuntimeError("Task 5 certificate generator output is missing")
    keyring = WORK_DIR / "server.keyring"
    keyring.write_text(
        "".join(f"{IDENTITIES[key]} {PSKS[key]}\n" for key in ("a", "b", "c", "d")),
        encoding="ascii",
    )
    keyring.chmod(0o600)
    (WORK_DIR / "held.scenario").write_text(
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        f"{quit_frame} quit\n",
        encoding="ascii",
    )


def assert_no_sensitive_material():
    for path in WORK_DIR.iterdir():
        if not path.is_file():
            continue
        if path.suffix not in (".log", ".trace") and ".report" not in path.name:
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        if "PRIVATE KEY" in text or "CORE_APP_TEST_PSK" in text:
            raise AssertionError(f"sensitive material marker in {path.name}")
        if any(psk in text for psk in PSKS.values()):
            raise AssertionError(f"test credential in {path.name}")


def execute_remote_steps():
    prepare_fixture()
    directory, directory_port, directory_port_file = start_directory(
        "directory", initialize=True
    )
    core_a = start_core("core_a", directory_port)
    core_a_port = WORK_DIR / "core_a.port"
    a_b = start_client("a_b", core_a_port, "b", 0)
    expect_client_ready(a_b, "b", 0)
    a_c = start_client("a_c", core_a_port, "c", 1)
    expect_client_ready(a_c, "c", 1)
    a_a = start_client("a_a", core_a_port, "a", 2)
    expect_client_ready(a_a, "a", 2)
    wait_store(3, {"a": 2, "b": 0, "c": 1})
    for client in (a_b, a_c, a_a):
        release_client(client)
    wait_process(core_a, timeout=60)
    expect_port_removed(core_a_port)
    expect_remote_trace(core_a, 3, 3, 3)

    core_b = start_core("core_b", directory_port)
    core_b_port = WORK_DIR / "core_b.port"
    b_d = start_client("b_d", core_b_port, "d", 0)
    expect_client_ready(b_d, "d", 0)
    b_b = start_client("b_b", core_b_port, "b", 1)
    expect_client_ready(b_b, "b", 1)
    b_c = start_client("b_c", core_b_port, "c", 2)
    expect_client_ready(b_c, "c", 2)
    b_a = start_client("b_a", core_b_port, "a", 2)
    wait_report("b_a", ".initial", 3, "a", child=b_a)
    wait_report("b_a", ".progress", 3, "a", 72, b_a)
    if (WORK_DIR / "b_a.report.ready").exists():
        raise AssertionError("A reached its preference before C was released")
    release_client(b_c)
    wait_report("b_a", ".ready", 2, "a", child=b_a)
    expect_report("b_a", ".initial", 3, "a")
    wait_store(4, {"a": 2, "b": 0, "c": 1, "d": 0})
    for client in (b_b, b_d, b_a):
        release_client(client)
    wait_process(core_b, timeout=60)
    expect_port_removed(core_b_port)
    expect_remote_trace(core_b, 4, 1, 1)
    check_existing_key_resolve(directory_port_file)
    expect_store(4, {"a": 2, "b": 0, "c": 1, "d": 0})
    terminate_process(directory)
    expect_port_removed(directory_port_file)

    run_offline()
    offline = non_network_trace(WORK_DIR / "offline.trace")
    if non_network_trace(WORK_DIR / "core_a.trace") != offline:
        raise AssertionError("core A network run changed the simulation trace")
    if non_network_trace(WORK_DIR / "core_b.trace") != offline:
        raise AssertionError("core B network run changed the simulation trace")
    (WORK_DIR / "scenario.summary").write_text(
        "remote: A B=0 C=1 A=2; B D=0 B=1 C=2 A initial=3 final=2; "
        "progress>=72; TLS+AUTH-v2 and World verified; existing-key probe A=2 candidate=3; "
        "offline traces equal\n",
        encoding="ascii",
    )
    print((WORK_DIR / "scenario.summary").read_text(encoding="ascii"), end="")


def execute_concurrent_steps():
    prepare_fixture(quit_frame=40000)
    directory, directory_port, directory_port_file = start_directory(
        "directory_concurrent", initialize=True
    )
    core_a = start(
        "concurrent_core_a", core_arguments("concurrent_core_a", directory_port, frames=40000)
    )
    core_b = start(
        "concurrent_core_b", core_arguments("concurrent_core_b", directory_port, frames=40000)
    )
    core_a_port = WORK_DIR / "concurrent_core_a.port"
    core_b_port = WORK_DIR / "concurrent_core_b.port"
    wait_port(core_a, core_a_port)
    wait_port(core_b, core_b_port)
    expect_store_exact(0, {})

    a_b = start_client("concurrent_a_b", core_a_port, "b", 0)
    b_c = start_client("concurrent_b_c", core_b_port, "c", 0)
    expect_client_ready(b_c, "c", 0)
    b_d = start_client("concurrent_b_d", core_b_port, "d", 1)
    expect_client_ready(a_b, "b", 0)
    expect_client_ready(b_d, "d", 1)
    wait_store(3, {"b": 0, "c": 0, "d": 1})
    expect_store_exact(3, {"b": 0, "c": 0, "d": 1})

    target_a = start_client("concurrent_a_identity", core_a_port, "a", 8)
    target_b = start_client("concurrent_b_identity", core_b_port, "a", 8)
    wait_report("concurrent_a_identity", ".initial", 1, "a", child=target_a)
    wait_report("concurrent_b_identity", ".initial", 2, "a", child=target_b)
    for target in (target_a, target_b):
        wait_for(
            f"{target.name} authenticated World progress",
            lambda target=target: (
                (read_report(target.name, ".progress") or {}).get("identity")
                == IDENTITIES["a"]
                and (read_report(target.name, ".progress") or {}).get("packets", 0) >= 2
            ),
            children=(target, core_a, core_b),
        )

    def committed():
        try:
            revision, records = read_store()
        except (OSError, AssertionError):
            return False
        return (
            revision == 4
            and len(records) == 4
            and records.get(IDENTITIES["a"]) in (1, 2)
        )

    wait_for(
        "one concurrent A record and one revision increment",
        committed,
        children=(target_a, target_b, core_a, core_b),
    )
    _, records = read_store()
    winner = records[IDENTITIES["a"]]
    expect_store_exact(4, {"a": winner, "b": 0, "c": 0, "d": 1})
    set_dynamic_expected_slot(target_a, winner)
    set_dynamic_expected_slot(target_b, winner)

    d_released = False
    if winner == 1:
        release_client(b_d)
        d_released = True
    wait_report("concurrent_a_identity", ".ready", winner, "a", child=target_a)
    wait_report("concurrent_b_identity", ".ready", winner, "a", child=target_b)
    for target in (target_a, target_b):
        before = progress_packets(target)
        set_progress_enabled(target, True)
        wait_progress_increase(target, "a", winner, before)
        set_progress_enabled(target, False)
    expect_store_exact(4, {"a": winner, "b": 0, "c": 0, "d": 1})

    release_client(target_a)
    release_client(target_b)
    release_client(a_b)
    release_client(b_c)
    if not d_released:
        release_client(b_d)
    wait_process(core_a, timeout=60)
    wait_process(core_b, timeout=60)
    expect_port_removed(core_a_port)
    expect_port_removed(core_b_port)
    expect_remote_trace(core_a, 2, 2, 2)
    expect_remote_trace(core_b, 3, 3, 3)
    expect_store_exact(4, {"a": winner, "b": 0, "c": 0, "d": 1})
    terminate_process(directory)
    expect_port_removed(directory_port_file)
    (WORK_DIR / "scenario.summary").write_text(
        f"concurrent: two live cores; A initial slots=1/2; durable A={winner}; "
        "revision 3->4 exactly once; one A record; both dynamic World reports "
        "converged and progressed; directory mTLS and device TLS+AUTH-v2 verified\n",
        encoding="ascii",
    )
    print((WORK_DIR / "scenario.summary").read_text(encoding="ascii"), end="")


def write_capacity_store():
    text = STORAGE.read_text(encoding="ascii")
    epoch_match = re.search(r"^epoch ([0-9a-f]{32})$", text, re.MULTILINE)
    if epoch_match is None:
        raise AssertionError("initialized store has no epoch")
    epoch = bytes.fromhex(epoch_match.group(1))
    records = [(f"full{i:04d}".encode("ascii"), i % 8) for i in range(1024)]
    hash_input = bytearray(b"BRIDIR1")
    hash_input.extend(epoch)
    hash_input.extend(struct.pack("<Q", len(records)))
    hash_input.extend(struct.pack("<I", len(records)))
    for key_id, slot in records:
        hash_input.extend(key_id)
        hash_input.extend(struct.pack("<I", slot))
    digest = hashlib.sha256(hash_input).hexdigest()
    output = (
        "# core_app remote identity directory 1\n"
        f"epoch {epoch.hex()}\n"
        f"revision {len(records)}\n"
        f"sha256 {digest}\n"
        + "".join(f"{key_id.hex()} {slot}\n" for key_id, slot in records)
    )
    temporary = WORK_DIR / "directory.capacity.tmp"
    with temporary.open("w", encoding="ascii") as stream:
        stream.write(output)
        stream.flush()
        os.fsync(stream.fileno())
    temporary.chmod(0o600)
    os.replace(temporary, STORAGE)
    directory_fd = os.open(WORK_DIR, os.O_RDONLY)
    try:
        os.fsync(directory_fd)
    finally:
        os.close(directory_fd)


def expect_phase_stats(core, resolves, minimum_snapshots, minimum_reconnects):
    stats = remote_stats(WORK_DIR / f"{core.name}.trace")
    if stats["resolve_ok"] != resolves or stats["pending"] < resolves:
        raise AssertionError(f"{core.name} resolve counts disagree")
    if stats["snapshots"] < minimum_snapshots or stats["reconnect"] < minimum_reconnects:
        raise AssertionError(f"{core.name} did not complete the required recovery")
    for field in ("content_conflict", "protocol_failed"):
        if stats[field] != 0:
            raise AssertionError(f"{core.name} reported {field}")


def execute_recovery_steps():
    prepare_fixture()
    crash_directory, directory_port, crash_port_file = start_directory(
        "directory_commit_crash", initialize=True, crash=True
    )
    crash_core = start_core("crash_core", directory_port)
    crash_core_port = WORK_DIR / "crash_core.port"
    crash_a = start_client("crash_a", crash_core_port, "a", 0)
    wait_process(crash_directory, expected=70)
    pause_process(crash_core)
    crash_offset = trace_offset(crash_core)
    wait_store(1, {"a": 0})
    crash_port_file.unlink()

    directory, _, directory_port_file = start_directory(
        "directory_retry", directory_port, journal=True
    )
    resume_process(crash_core)
    wait_trace(crash_core, "event=identity_directory_remote result=degraded stage=sync")
    expect_retry_recovery(crash_core, crash_offset)
    expect_retry_journal("directory_commit_crash", "directory_retry", "a", 0)
    expect_client_ready(crash_a, "a", 0)
    expect_store(1, {"a": 0})
    wait_trace(crash_core, "event=identity_directory_remote result=snapshot_ok stage=snapshot")
    release_client(crash_a)
    wait_process(crash_core)
    expect_port_removed(crash_core_port)
    expect_remote_trace(crash_core, 1, 1, 1)
    expect_phase_stats(crash_core, 1, 2, 1)
    terminate_process(directory)
    expect_port_removed(directory_port_file)

    outage_crash, _, outage_crash_port = start_directory(
        "directory_outage", directory_port, crash=True
    )
    outage_core = start_core("outage_core", directory_port)
    outage_core_port = WORK_DIR / "outage_core.port"
    outage_a = start_client("outage_a", outage_core_port, "a", 0)
    expect_client_ready(outage_a, "a", 0)
    outage_b = start_client("outage_b", outage_core_port, "b", 1)
    wait_process(outage_crash, expected=70)
    pause_process(outage_core)
    outage_offset = trace_offset(outage_core)
    wait_store(2, {"a": 0, "b": 1})
    resume_process(outage_core)
    before_a = progress_packets(outage_a)
    set_progress_enabled(outage_a, True)
    wait_progress_increase(outage_a, "a", 0, before_a)
    set_progress_enabled(outage_a, False)
    pause_process(outage_core)
    outage_crash_port.unlink()
    directory, _, directory_port_file = start_directory(
        "directory_normal_restart", directory_port, journal=True
    )
    resume_process(outage_core)
    wait_trace(outage_core, "event=identity_directory_remote result=degraded stage=sync")
    expect_retry_recovery(outage_core, outage_offset)
    expect_retry_journal("directory_outage", "directory_normal_restart", "b", 1)
    wait_trace(outage_core, "event=identity_directory_remote result=snapshot_ok stage=snapshot")
    expect_client_ready(outage_b, "b", 1)
    expect_store(2, {"a": 0, "b": 1})
    release_client(outage_b)
    release_client(outage_a)
    wait_process(outage_core)
    expect_port_removed(outage_core_port)
    expect_remote_trace(outage_core, 2, 1, 1)
    expect_phase_stats(outage_core, 1, 2, 1)
    terminate_process(directory)
    expect_port_removed(directory_port_file)

    write_capacity_store()
    expect_store(1024, {})
    directory, directory_port, directory_port_file = start_directory(
        "directory_capacity", directory_port, journal=True
    )
    capacity_core = start_core("capacity_core", directory_port)
    capacity_port = WORK_DIR / "capacity_core.port"
    client_d = start_client("capacity_d", capacity_port, "d", 0)
    expect_client_ready(client_d, "d", 0)
    wait_trace(capacity_core, "event=identity_directory_remote result=capacity_terminal stage=resolve")
    expect_store(1024, {})
    pause_process(capacity_core)
    terminate_process(directory)
    expect_port_removed(directory_port_file)
    directory, _, directory_port_file = start_directory(
        "directory_capacity_restart", directory_port, journal=True
    )
    resume_process(capacity_core)
    wait_capacity_recovery(capacity_core)
    initial_requests = read_request_journal("directory_capacity")
    restarted_requests = read_request_journal("directory_capacity_restart")
    if initial_requests != [(IDENTITIES["d"], 0)] or restarted_requests:
        raise AssertionError("capacity restart repeated the on-wire D RESOLVE")
    capacity_trace = (WORK_DIR / "capacity_core.trace").read_text(encoding="utf-8")
    if capacity_trace.count("event=identity_directory_remote result=pending stage=resolve") != 1:
        raise AssertionError("capacity restart generated another device resolution")
    if capacity_trace.count("result=capacity_terminal") != 1:
        raise AssertionError("capacity terminal was not latched exactly once")
    release_client(client_d)
    wait_process(capacity_core)
    expect_port_removed(capacity_port)
    stats = remote_stats(WORK_DIR / "capacity_core.trace")
    if (
        stats["resolve_ok"] != 0
        or stats["capacity_terminal"] != 1
        or stats["pending"] == 0
        or stats["content_conflict"] != 0
    ):
        raise AssertionError("capacity terminal restart statistics disagree")
    terminate_process(directory)
    expect_port_removed(directory_port_file)
    (WORK_DIR / "scenario.summary").write_text(
        "recovery: crash=70; same candidate A=0; revision=1 exactly once; "
        "normal restart persisted through revision=2; authenticated World progressed "
        "during outage; ordered resolve_ok before recovered; request journals matched; "
        "FULL recovered; capacity=1024 exact one D RESOLVE across restart\n",
        encoding="ascii",
    )
    print((WORK_DIR / "scenario.summary").read_text(encoding="ascii"), end="")


def main():
    global ARGS, WORK_DIR, CERT_DIR, STORAGE
    parser = argparse.ArgumentParser()
    parser.add_argument("--mode", choices=("remote", "recovery", "concurrent"), required=True)
    parser.add_argument("--work-dir", type=Path, required=True)
    parser.add_argument("--directory", type=Path, required=True)
    parser.add_argument("--core-app", type=Path, required=True)
    parser.add_argument("--net-client", type=Path, required=True)
    ARGS = parser.parse_args()
    WORK_DIR = ARGS.work_dir.resolve()
    if WORK_DIR == Path(WORK_DIR.anchor):
        raise ValueError("work directory must not be the filesystem root")
    if WORK_DIR.exists():
        shutil.rmtree(WORK_DIR)
    WORK_DIR.mkdir(parents=True)
    ARGS.directory = ARGS.directory.resolve()
    ARGS.core_app = ARGS.core_app.resolve()
    ARGS.net_client = ARGS.net_client.resolve()
    CERT_DIR = ARGS.directory.parent / "core_app_identity_directory_test_certs"
    STORAGE = WORK_DIR / "directory.store"
    try:
        if ARGS.mode == "remote":
            execute_remote_steps()
        elif ARGS.mode == "concurrent":
            execute_concurrent_steps()
        else:
            execute_recovery_steps()
        assert_no_sensitive_material()
    finally:
        cleanup()


if __name__ == "__main__":
    main()
