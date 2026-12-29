#!/usr/bin/env python3
"""Run a paced process with parent-death cleanup and confirmed reaping."""

import ctypes
import json
import os
import select
import signal
import subprocess
import sys
import time
import traceback

received_signal = 0


def atomic_write(path, text):
    temporary = "%s.tmp.%d" % (path, os.getpid())
    with open(temporary, "w", encoding="utf-8") as output:
        output.write(text)
        output.flush()
    os.replace(temporary, path)


def signal_handler(signum, _frame):
    global received_signal
    received_signal = signum


def parent_closed(control_fd, delay):
    readable, _, _ = select.select([control_fd], [], [], delay)
    if not readable:
        return False
    try:
        return not os.read(control_fd, 1)
    except OSError:
        return True


def stop_reason(deadline, stop_file=None):
    if received_signal:
        return "signal:%d" % received_signal
    if stop_file is not None and os.path.exists(stop_file):
        return "requested"
    if time.monotonic() >= deadline:
        return "timeout"
    return None


def signal_process_group(child, sig):
    try:
        os.killpg(child.pid, sig)
    except ProcessLookupError:
        return False
    except PermissionError as error:
        if sys.platform != "darwin":
            raise
        # macOS may return EPERM when the child exits between poll and the
        # process-group signal. A bounded wait distinguishes that exit race
        # from a persistent permission failure on a still-running process.
        try:
            child.wait(timeout=0.1)
        except subprocess.TimeoutExpired:
            raise error
        return False
    return child.poll() is None


def kill_and_reap(child):
    if child.poll() is None:
        for sig in (signal.SIGCONT, signal.SIGKILL):
            try:
                os.killpg(child.pid, sig)
            except (ProcessLookupError, PermissionError):
                pass
    if child.poll() is None:
        try:
            child.kill()
        except (ProcessLookupError, PermissionError):
            pass
    deadline = time.monotonic() + 1.0
    while child.poll() is None and time.monotonic() < deadline:
        time.sleep(0.001)
    return child.poll(), child.poll() is not None


def write_status(prefix, child, reason, returncode, reaped):
    atomic_write(prefix + ".status", json.dumps({
        "pid": child.pid,
        "pgid": child.pid,
        "reason": reason,
        "reaped": reaped,
        "returncode": returncode,
    }, sort_keys=True) + "\n")


def linux_parent_death_setup(libc, expected_parent):
    def setup():
        if libc.prctl(1, signal.SIGKILL, 0, 0, 0) != 0:
            raise OSError("prctl(PR_SET_PDEATHSIG) failed")
        if os.getppid() != expected_parent:
            os.kill(os.getpid(), signal.SIGKILL)
    return setup


def run_guardian(control_fd, prefix, timeout_ms, command, stop_file=None):
    global received_signal
    received_signal = 0
    for sig in (signal.SIGHUP, signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, signal_handler)
    preexec_fn = None
    libc = None
    if sys.platform.startswith("linux"):
        libc = ctypes.CDLL(None)
        preexec_fn = linux_parent_death_setup(libc, os.getpid())
    try:
        child = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                                 start_new_session=True, preexec_fn=preexec_fn)
    except BaseException:
        os.close(control_fd)
        raise
    deadline = time.monotonic() + timeout_ms / 1000.0
    reason = "guardian-error"
    try:
        atomic_write(prefix + ".server.pid", "%d\n" % child.pid)
        reason = "exit"
        while child.poll() is None:
            reason = stop_reason(deadline, stop_file)
            if reason:
                break
            if parent_closed(control_fd, 0):
                reason = "parent-death"
                break
            if not signal_process_group(child, signal.SIGSTOP):
                continue
            if parent_closed(control_fd, 0.001):
                reason = "parent-death"
                break
            reason = stop_reason(deadline, stop_file)
            if reason:
                break
            if child.poll() is not None:
                break
            if not signal_process_group(child, signal.SIGCONT):
                continue
            if parent_closed(control_fd, 0.00005):
                reason = "parent-death"
                break
    except BaseException:
        reason = "guardian-error"
        traceback.print_exc()
    finally:
        os.close(control_fd)
    if reason is None:
        reason = "exit"
    if reason == "exit":
        returncode = child.wait()
        reaped = True
    else:
        returncode, reaped = kill_and_reap(child)
    write_status(prefix, child, reason, returncode, reaped)
    if reason != "exit":
        print("supervisor: %s; server pid=%d reaped=%s rc=%s" %
              (reason, child.pid, "true" if reaped else "false",
               returncode if returncode is not None else "unknown"), file=sys.stderr)
    if reason == "exit":
        return returncode
    if reason == "requested":
        return 0 if reaped else 1
    if reason == "timeout":
        return 124
    if reason.startswith("signal:"):
        return 128 + received_signal
    if reason == "parent-death":
        return 125
    return 1


def run_supervisor(prefix, timeout_ms, command, stop_file=None):
    atomic_write(prefix + ".supervisor.pid", "%d\n" % os.getpid())
    control_read, control_write = os.pipe()
    guardian_command = [
        sys.executable, os.path.abspath(__file__), "--guardian-fd", str(control_read),
        "--pid-prefix", prefix, "--timeout-ms", str(timeout_ms),
    ]
    if stop_file is not None:
        guardian_command += ["--stop-file", stop_file]
    guardian_command += ["--"] + command
    try:
        guardian = subprocess.Popen(guardian_command, pass_fds=(control_read,),
                                    start_new_session=True)
    except BaseException:
        os.close(control_read)
        os.close(control_write)
        raise
    os.close(control_read)
    atomic_write(prefix + ".guardian.pid", "%d\n" % guardian.pid)
    try:
        returncode = guardian.wait()
    finally:
        os.close(control_write)
    if returncode != 0:
        print("supervisor: guardian rc=%d; status=%s.status" %
              (returncode, prefix), file=sys.stderr)
    return returncode


def main():
    arguments = sys.argv[1:]
    guardian_fd = None
    if arguments[:1] == ["--guardian-fd"]:
        if len(arguments) < 3:
            raise SystemExit("missing guardian fd")
        guardian_fd = int(arguments[1])
        arguments = arguments[2:]
    usage = "usage: supervisor.py --pid-prefix PATH --timeout-ms MS [--stop-file PATH] -- COMMAND..."
    if len(arguments) < 5 or arguments[0] != "--pid-prefix" or \
            arguments[2] != "--timeout-ms":
        raise SystemExit(usage)
    prefix = arguments[1]
    timeout_ms = int(arguments[3])
    arguments = arguments[4:]
    stop_file = None
    if arguments[:1] == ["--stop-file"]:
        if len(arguments) < 3:
            raise SystemExit("missing stop file")
        stop_file = arguments[1]
        arguments = arguments[2:]
    if arguments[:1] != ["--"]:
        raise SystemExit(usage)
    command = arguments[1:]
    if timeout_ms <= 0 or not command:
        raise SystemExit("timeout must be positive and command must be nonempty")
    if guardian_fd is None:
        result = run_supervisor(prefix, timeout_ms, command, stop_file)
    else:
        result = run_guardian(guardian_fd, prefix, timeout_ms, command, stop_file)
    raise SystemExit(result)


if __name__ == "__main__":
    main()
