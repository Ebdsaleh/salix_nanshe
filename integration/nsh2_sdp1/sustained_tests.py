"""Linux controller processes, genuine CPU model loads and NSH2/SDP1 receipts."""

import hashlib
import json
import select
import socket
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

from tiny_model import write
from witness import A, Client, Codec, StartupFailure, Tests, frame, snapshot_rows

EXE = Path(sys.argv[1]).resolve()
MIB = 1 << 20


def status(name):
    result = subprocess.check_output([EXE, "--describe-" + name], timeout=3)
    obj = json.loads(result)
    if obj["contract"] != "nanshe." + name + "/1":
        raise ValueError("wrong contract")
    return obj


def send(**obj):
    print(json.dumps(obj, sort_keys=True), flush=True)


def controller():
    root = Path(sys.argv[3])
    kind = sys.argv[4]
    peer = Tests(root, str(EXE), Codec())
    saved = root / (A + ".sdp")
    # The harness carries a previously validated receipt digest across process restarts.
    pin = sys.argv[5]
    started = time.monotonic()
    client = Client(
        peer,
        expected=pin,
        model=root / ("repeat.gguf" if kind in ("cancel", "partial", "pressure_lead", "crash") else "fixture.gguf"),
        settings=["--threads=1", "--tokens=128", *sys.argv[6:]],
        supervised=True,
        report=True,
        stop=lambda: (root / "stop").exists(),
    )
    try:
        try:
            client.start()
        except StartupFailure as failure:
            send(state=failure.reason, code=failure.process_exit, pending=failure.pending)
            return
        send(state="admitted", wait_ms=int((time.monotonic() - started) * 1000))
        line = sys.stdin.readline()
        if not line:
            return
        client.prompt(line.strip())
        if kind == "pressure_lead":
            send(state="accepted", ticket=client.ticket)
        if kind == "crash":
            # Hold the controller after a verified Accepted and before any Ack.
            send(state="accepted", ticket=client.ticket)
            sys.stdin.readline()
            return
        if kind == "drop":
            # Controller loss after Accepted: no positive End/Ack, therefore
            # no durable pair, even if the model finishes its decode.
            client.s.close()
            exit_code = client.proc.wait(timeout=10)
            send(
                state="disconnected",
                exit_code=exit_code,
                durable=hashlib.sha256(saved.read_bytes()).hexdigest() if saved.exists() else "new",
                receipt=peer.pins.get(A),
            )
            return
        if kind == "cancel":
            client.cancel()
        result = client.result()
        if kind in ("hold", "hold_duplicate"):
            send(state="awaiting_ack", result=result)
            if not sys.stdin.readline():
                return
        if kind in ("duplicate", "hold_duplicate"):
            client.send(frame(6, 2, 1))
            client.send(frame(6, 2, 1))
            client.s.shutdown(socket.SHUT_WR)
            client.finish(2)
        else:
            client.ack()
        send(
            state="retired",
            result=result,
            stop=client.final[1],
            bytes=len(client.body),
            cancel_acks=len(client.acks),
            receipt=peer.pins.get(A),
            measured=client.resources,
            durable=hashlib.sha256(saved.read_bytes()).hexdigest() if saved.exists() else "new",
        )
    finally:
        client.close()


class Sustained(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="sustained pool ")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.pins = {}
        self.idle()
        self.addCleanup(self.idle)

    def wait_for(self, check, seconds=4):
        end = time.monotonic() + seconds
        while not check():
            if time.monotonic() >= end:
                self.fail(f"pool did not converge: {status('pool')} {status('contention')}")
            time.sleep(0.01)

    def depth(self, n):
        self.wait_for(lambda: status("contention")["waiting"] == n)

    def idle(self):
        self.wait_for(lambda: not status("pool")["active"])
        self.depth(0)
        self.assertEqual(status("pool")["ram_reserved_bytes"], 0)
        self.assertEqual(status("contention")["expired_waiters"], 0)

    def launch(self, key, *settings, kind="complete"):
        root = self.root / key
        if not root.exists():
            root.mkdir(mode=0o700)
            write(root / "fixture.gguf", "granite")
            write(root / "repeat.gguf", "granite", repeat=True)
        proc = subprocess.Popen(
            [
                sys.executable,
                "-B",
                __file__,
                EXE,
                "controller",
                root,
                kind,
                self.pins.get(key, "new"),
                *settings,
            ],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
        )

        def cleanup():
            if proc.poll() is None:
                proc.kill()
            proc.communicate(timeout=5)

        self.addCleanup(cleanup)
        return (key, proc)

    def receive(self, job, state="admitted"):
        name, child = job
        self.assertTrue(select.select([child.stdout], [], [], 10)[0], name)
        raw = child.stdout.readline()
        self.assertTrue(raw, (name, child.poll()))
        reply = json.loads(raw)
        self.assertEqual(reply["state"], state, (name, reply))
        if state not in ("admitted", "accepted", "awaiting_ack"):
            self.assertEqual(child.wait(timeout=4), 0)
            self.assertEqual(child.stdout.read(), "")
            if state not in ("retired", "disconnected"):
                self.assertFalse(reply["pending"])
        return reply

    def start(self, key, *settings, kind="complete"):
        job = self.launch(key, *settings, kind=kind)
        self.receive(job)
        return job

    def submit(self, job, message="turn"):
        key, child = job
        child.stdin.write(key + " " + message + "\n")
        child.stdin.flush()

    def verify(self, job, outcome=1, duplicate=False):
        key = job[0]
        old = self.pins.get(key, "new")
        result = self.receive(job, "retired")
        self.assertEqual(result["result"], outcome)
        if outcome == 1 and not duplicate:
            self.assertEqual(result["durable"], result["receipt"])
            self.assertNotEqual(old, result["receipt"])
            self.pins[key] = result["receipt"]
        else:
            self.assertIsNone(result["receipt"])
            self.assertEqual(result["durable"], old)
        if outcome == 5:
            self.assertEqual(result["cancel_acks"], 1)
        return result

    def settle(self, job):
        self.submit(job)
        return self.verify(job)

    def test_reuse_before_receipt_and_restart(self):
        # The old controller is alive with an outstanding receipt while a
        # different endpoint reuses its memory and the next waiter queues.
        cap, wait = "--pool-mib=96", "--pool-wait-ms=5000"
        self.settle(self.start("origin", cap))
        saved = self.root / "origin" / (A + ".sdp")
        for action in ("ack", "duplicate", "crash"):
            trusted = self.pins["origin"]
            kind = "hold_duplicate" if action == "duplicate" else "hold"
            old = self.start("origin", cap, kind=kind)
            first = self.launch("first", cap, wait, kind="cancel")
            self.depth(1)
            next_job = self.launch("next", "--pool-mib=128", wait)
            self.depth(2)
            self.submit(old)
            self.assertEqual(self.receive(old, "awaiting_ack")["result"], 1)
            grant = self.receive(first)
            self.depth(1)
            self.assertIsNone(old[1].poll())
            self.assertEqual(hashlib.sha256(saved.read_bytes()).hexdigest(), trusted)
            before = status("pool")
            self.assertEqual(before["active"], 1)
            self.assertEqual(before["ram_cap_bytes"], 96 * MIB)
            if action == "crash":
                old[1].kill()
                self.assertEqual(old[1].wait(timeout=4), -9)
            else:
                self.submit(old)
                self.verify(old, duplicate=action == "duplicate")
            self.assertEqual(status("pool")["active"], 1)
            self.submit(first, "x" * 850)
            self.verify(first, 5)
            successor = self.receive(next_job)
            self.depth(0)
            after = status("pool")
            self.assertEqual(after["ram_cap_bytes"], 128 * MIB)
            self.assertEqual(after["active"], 1)
            self.settle(next_job)
            self.idle()
            self.assertEqual(hashlib.sha256(saved.read_bytes()).hexdigest(), self.pins["origin"])
            self.assertEqual(self.pins["origin"] == trusted, action != "ack")
            self.settle(self.start("origin", cap))
            self.idle()
            print("HANDOFF", json.dumps(dict(action=action, before=before, after=after,
                                             waits=[grant["wait_ms"], successor["wait_ms"]],
                                             retired=status("pool")["active"])))

    def test_two_slot_waves_with_cancellation_and_replay(self):
        cap = "--pool-mib=180"
        wait = "--pool-wait-ms=5000"
        for key in ("active", "survivor", "first", "next"):
            self.settle(self.start(key, cap))
        for wave in range(3):
            previous = self.pins.copy()
            active = self.start("active", cap, kind="cancel")
            survivor = self.start("survivor", cap)
            stopped = self.launch("stopped", cap, wait)
            self.depth(1)
            first = self.launch("first", cap, wait, kind="duplicate" if wave == 1 else "complete")
            self.depth(2)
            following = self.launch("next", cap, wait)
            self.depth(3)
            marker = self.root / "stopped" / "stop"
            marker.touch()
            self.assertEqual(self.receive(stopped, "load_cancelled")["code"], 54)
            marker.unlink()
            self.depth(2)
            self.submit(active, "x" * 850)
            self.verify(active, 5)
            one = self.receive(first)
            self.depth(1)
            pool = status("pool")
            self.assertEqual(pool["active"], 2)
            self.assertLessEqual(pool["ram_reserved_bytes"], 180 * MIB)
            self.assertFalse(select.select([following[1].stdout], [], [], 0)[0])
            self.submit(first)
            self.verify(first, duplicate=wave == 1)
            two = self.receive(following)
            self.depth(0)
            self.submit(survivor)
            self.submit(following)
            self.verify(survivor)
            self.verify(following)
            self.idle()
            for key, pin in previous.items():
                self.assertEqual(self.pins[key] == pin, key == "active" or (key == "first" and wave == 1))
            print("WAVE", json.dumps(dict(wave=wave, pool=pool, grants=["first", "next"],
                                          wait_ms=[one["wait_ms"], two["wait_ms"]],
                                          retired=status("pool")["active"])))
        self.settle(self.start("active", cap))
        self.settle(self.start("stopped", cap))
        self.idle()

    def test_fifo_and_multiple_rotations(self):
        for turn in range(3):
            holder = self.start("holder", "--pool-mib=96")
            line = []
            order = ["alpha", "beta", "gamma"]
            for key in order[turn:] + order[:turn]:
                line.append(self.launch(key, "--pool-mib=96", "--pool-wait-ms=5000"))
                self.depth(len(line))
            self.receive(self.launch("late", "--pool-mib=512"), "ram_reservation")
            self.settle(holder)
            grants = []
            for i, job in enumerate(line):
                entry = self.receive(job)
                self.depth(len(line) - i - 1)
                sample = status("pool")
                self.assertEqual(sample["active"], 1)
                self.assertLessEqual(sample["ram_reserved_bytes"], 96 * MIB)
                grants.append([job[0], entry["wait_ms"]])
                self.settle(job)
            print("FIFO", json.dumps(grants))
            self.idle()
        self.assertEqual(len(set(self.pins.values())), 4)

    def test_no_bypass_when_later_request_would_fit(self):
        holder = self.start("holder", "--pool-mib=256")
        first = self.launch("strict", "--pool-mib=96", "--pool-wait-ms=5000")
        self.depth(1)
        # Two ordinary children fit in 256 MiB. An active FIFO head needing
        # exclusive capacity must be honoured even by a nonwaiting newcomer.
        self.receive(self.launch("late"), "ram_reservation")
        next_job = self.launch("second", "--pool-wait-ms=5000")
        self.depth(2)
        (self.root / "strict" / "stop").touch()
        self.receive(first, "load_cancelled")
        self.receive(next_job)
        self.assertEqual(status("pool")["active"], 2)
        self.settle(next_job)
        self.settle(holder)
        self.settle(self.start("late"))

    def test_impossible_cap_never_takes_a_ticket(self):
        holder = self.start("holder", "--pool-mib=96")
        prior = self.launch("first", "--pool-mib=96", "--pool-wait-ms=5000")
        self.depth(1)
        bad = self.launch("impossible", "--pool-mib=64", "--pool-wait-ms=5000")
        self.assertTrue(select.select([bad[1].stdout], [], [], 2)[0])
        self.assertEqual(self.receive(bad, "ram_reservation")["code"], 51)
        self.depth(1)
        self.settle(holder)
        self.receive(prior)
        self.settle(prior)

    def test_load_deadline_is_not_extended_by_pool_wait(self):
        holder = self.start("holder", "--pool-mib=96")
        contender = self.launch("short", "--pool-wait-ms=5000", "--load-ms=400")
        self.depth(1)
        # The controller and endpoint clocks start separately. Either may
        # observe the deadline first. No startup outcome authorizes a turn.
        proc = contender[1]
        self.assertTrue(select.select([proc.stdout], [], [], 3)[0])
        reply = json.loads(proc.stdout.readline())
        self.assertIn(reply["state"], ("controller_deadline", "load_deadline", "load_cancelled"))
        self.assertEqual(proc.wait(timeout=3), 0)
        self.depth(0)
        self.assertFalse((self.root / "short" / (A + ".sdp")).exists())
        self.settle(holder)
        self.settle(self.start("short"))

    def test_expiry_cancellation_and_queue_death(self):
        holder = self.start("holder", "--pool-mib=96")
        line = [self.launch(k, "--pool-wait-ms=600") for k in ("one", "two")]
        self.depth(2)
        for job in line:
            self.assertEqual(self.receive(job, "ram_reservation")["code"], 51)
        self.depth(0)
        abandoned = self.launch("abandoned", "--pool-wait-ms=5000")
        self.depth(1)
        cancelled = self.launch("cancelled", "--pool-wait-ms=5000")
        self.depth(2)
        following = self.launch("one", "--pool-wait-ms=5000")
        self.depth(3)
        abandoned[1].kill()
        abandoned[1].wait(timeout=3)
        self.depth(2)
        (self.root / "cancelled" / "stop").touch()
        self.assertEqual(self.receive(cancelled, "load_cancelled")["code"], 54)
        self.depth(1)
        holder[1].kill()
        holder[1].wait(timeout=3)
        self.receive(following)
        self.settle(following)
        for key in ("holder", "abandoned", "cancelled"):
            self.assertFalse((self.root / key / (A + ".sdp")).exists())
        self.settle(self.start("two", "--pool-mib=96"))

    def test_expired_live_lease_blocks_waiters_until_retirement(self):
        holder = self.start("expired", "--pool-mib=96", "--lease-ms=500")
        other = self.launch("next", "--pool-mib=96", "--pool-wait-ms=5000")
        self.depth(1)
        self.wait_for(lambda: status("pool")["expired"] == 1)
        self.assertEqual(status("pool")["active"], 1)
        self.assertEqual(status("contention")["waiting"], 1)
        self.submit(holder)
        self.assertEqual(self.verify(holder, 4)["stop"], 9)
        self.receive(other)
        self.settle(other)
        self.settle(self.start("expired"))

    def test_cancelled_head_releases_queue_for_next_controller(self):
        # Stop the first queued controller without stopping the loaded
        # holder. The second waiter must become the sole FIFO head and
        # receive the next grant after the holder retires.
        holder = self.start("holder", "--pool-mib=96")
        head = self.launch("head", "--pool-mib=96", "--pool-wait-ms=5000")
        self.depth(1)
        successor = self.launch("successor", "--pool-mib=96", "--pool-wait-ms=5000")
        self.depth(2)
        (self.root / "head" / "stop").touch()
        stopped = self.receive(head, "load_cancelled")
        self.assertEqual(stopped["code"], 54)
        self.depth(1)
        self.assertEqual(status("pool")["active"], 1)
        self.assertFalse((self.root / "head" / (A + ".sdp")).exists())
        self.settle(holder)
        self.receive(successor)
        self.assertEqual(status("pool")["active"], 1)
        self.settle(successor)
        self.idle()
        (self.root / "head" / "stop").unlink()  # New controller, fresh Stop signal.
        self.settle(self.start("head", "--pool-mib=96"))
        self.idle()

    def test_staggered_refusal_does_not_block_existing_waiter(self):
        holder = self.start("holder", "--pool-mib=96")
        waiter = self.launch("waiter", "--pool-mib=96", "--pool-wait-ms=5000")
        self.depth(1)
        # An impossible minimum reservation is refused immediately and
        # must not consume a queue ticket or disturb the waiting controller.
        rejected = self.launch("impossible", "--pool-mib=64", "--pool-wait-ms=5000")
        failure = self.receive(rejected, "ram_reservation")
        self.assertEqual(failure["code"], 51)
        self.depth(1)
        self.assertEqual(status("pool")["active"], 1)
        self.settle(holder)
        self.receive(waiter)
        self.settle(waiter)
        self.idle()

    def test_staggered_load_crash_handoff_and_recovery(self):
        # The holder is already loaded, while two later independent model
        # processes wait for the same aggregate memory. Killing the holder
        # must release the kernel-held lease without promoting its unsent turn.
        for cycle in range(3):
            saved = self.root / "loaded" / (A + ".sdp")
            prior = self.pins.get("loaded", "new")
            if cycle:
                self.assertEqual(hashlib.sha256(saved.read_bytes()).hexdigest(), prior)
            else:
                self.assertFalse(saved.exists())
            holder = self.start("loaded", "--pool-mib=96")
            first = self.launch("queued_first", "--pool-mib=96", "--pool-wait-ms=5000")
            self.depth(1)
            second = self.launch("queued_second", "--pool-mib=96", "--pool-wait-ms=5000")
            self.depth(2)
            holder[1].kill()
            self.assertEqual(holder[1].wait(timeout=4), -9)
            self.receive(first)
            self.depth(1)
            self.assertEqual(status("pool")["active"], 1)
            self.settle(first)
            self.receive(second)
            self.depth(0)
            self.settle(second)
            self.idle()
            # Earlier successful restarts committed history. Only that pin may survive.
            after = hashlib.sha256(saved.read_bytes()).hexdigest() if saved.exists() else "new"
            self.assertEqual(after, prior)
            self.settle(self.start("loaded", "--pool-mib=96"))
            self.idle()

    def test_cancelled_waiter_then_crashed_holder_releases_next(self):
        # Three independent controller processes: a loaded model, a cancelled
        # FIFO head and a surviving waiter. Cancellation must not retain a
        # ticket; subsequent process death must release the kernel reservation.
        holder = self.start("holder", "--pool-mib=96")
        cancelled = self.launch("cancelled", "--pool-mib=96", "--pool-wait-ms=5000")
        self.depth(1)
        survivor = self.launch("survivor", "--pool-mib=96", "--pool-wait-ms=5000")
        self.depth(2)
        (self.root / "cancelled" / "stop").touch()
        rejected = self.receive(cancelled, "load_cancelled")
        self.assertEqual(rejected["code"], 54)
        self.depth(1)
        self.assertEqual(status("pool")["active"], 1)
        holder[1].kill()
        holder[1].wait(timeout=4)
        self.receive(survivor)
        self.depth(0)
        self.settle(survivor)
        self.idle()
        self.assertFalse((self.root / "cancelled" / (A + ".sdp")).exists())
        self.assertFalse((self.root / "holder" / (A + ".sdp")).exists())
        (self.root / "cancelled" / "stop").unlink()  # New controller, fresh Stop signal.
        self.settle(self.start("cancelled", "--pool-mib=96"))
        self.settle(self.start("holder", "--pool-mib=96"))
        self.idle()

    def test_staggered_active_crash_with_waiter_and_restarted_conversation(self):
        # Preserve a committed pin, then kill the active controller after
        # admission while another model child waits for its memory. The
        # kernel lease must disappear with the crashed endpoint, not by PID
        # timeout or by treating the old Final as a receipt.
        self.settle(self.start("primary", "--pool-mib=96"))
        trusted = self.pins["primary"]
        active = self.start("primary", "--pool-mib=96", kind="crash")
        waiting = self.launch("secondary", "--pool-mib=96", "--pool-wait-ms=5000")
        self.depth(1)
        self.submit(active, "x" * 850)
        self.assertGreater(self.receive(active, "accepted")["ticket"], 0)
        active[1].kill()
        self.assertEqual(active[1].wait(timeout=4), -9)
        self.receive(waiting)
        self.depth(0)
        self.settle(waiting)
        self.idle()
        saved = self.root / "primary" / (A + ".sdp")
        self.assertEqual(hashlib.sha256(saved.read_bytes()).hexdigest(), trusted)
        self.settle(self.start("primary", "--pool-mib=96"))
        self.assertNotEqual(self.pins["primary"], trusted)
        self.idle()

    def test_stale_live_lease_does_not_grant_on_expiry(self):
        holder = self.start("holder", "--pool-mib=96", "--lease-ms=500")
        self.wait_for(lambda: status("pool")["expired"] == 1)
        waiting = self.launch("waiting", "--pool-mib=96", "--pool-wait-ms=5000")
        self.depth(1)
        # A live process with an expired lease is still charged. Expiry
        # revokes its right to commit, but cannot prove process retirement.
        self.assertEqual(status("pool")["active"], 1)
        self.submit(holder)
        refused = self.verify(holder, 4)
        self.assertEqual(refused["stop"], 9)
        self.receive(waiting)
        self.settle(waiting)
        self.idle()
        self.settle(self.start("holder", "--pool-mib=96"))
        self.idle()

    def test_pressure_restart_and_isolated_receipts(self):
        for key in ("west", "east"):
            self.settle(self.start(key))
        for cycle in range(4):
            first = self.start("west", "--pool-mib=180", kind="pressure_lead")
            second = self.start("east", "--pool-mib=180", kind="partial")
            pair = status("pool")
            self.assertEqual(pair["active"], 2)
            self.assertLessEqual(pair["ram_reserved_bytes"], 180 * MIB)
            self.submit(first)
            # Ensure west observed the shared cap while east still holds its
            # reservation. Writing to two stdin pipes is not an admission barrier.
            self.assertGreater(self.receive(first, "accepted")["ticket"], 0)
            self.submit(second)
            reports = [self.verify(job, 2) for job in (first, second)]
            data = [r["measured"] for r in reports]
            for r in reports:
                self.assertEqual((r["stop"], r["bytes"]), (4, 64))
                self.assertTrue(r["measured"]["warning"])
                self.assertEqual(r["measured"]["placement"], "cpu_buffers")
            self.assertEqual([m["context_selected"] for m in data], [2048, 1024])
            self.assertEqual([m["token_ceiling"] for m in data], [64, 64])
            print(
                "PRESSURE",
                json.dumps(
                    {
                        "cycle": cycle,
                        "pool": pair,
                        "context": [m["context_selected"] for m in data],
                        "ceiling": [m["token_ceiling"] for m in data],
                        "peak": [m["rss_peak_bytes"] for m in data],
                    },
                    sort_keys=True,
                ),
            )
            self.idle()
            for key in ("west", "east"):
                self.settle(self.start(key))
        solo = self.start("west", "--pool-mib=180", kind="partial")
        self.submit(solo)
        reply = self.verify(solo, 2)
        self.assertEqual((reply["bytes"], reply["measured"]["context_selected"]), (128, 2048))
        self.assertNotEqual(self.pins["west"], self.pins["east"])
        for key in ("west", "east"):
            raw = (self.root / key / (A + ".sdp")).read_bytes()
            rows = snapshot_rows(raw, A, False)
            self.assertEqual(len(rows), 4)
            self.assertNotIn(b"east" if key == "west" else b"west", raw)

    def test_active_transport_loss_never_commits_and_releases_pool(self):
        # Repeated loss of the authenticated controller after Accepted must
        # retire its worker, release the model reservation and leave the
        # independently retained history digest unchanged.
        self.settle(self.start("saved", "--pool-mib=96"))
        trusted = self.pins["saved"]
        for cycle in range(3):
            lost = self.start("saved", "--pool-mib=96", kind="drop")
            self.submit(lost, "x" * 850)
            reply = self.receive(lost, "disconnected")
            self.assertNotEqual(reply["exit_code"], 0)
            self.assertEqual(reply["durable"], trusted)
            self.assertIsNone(reply["receipt"])
            self.idle()
            # A different controller must be able to load immediately after
            # the previous worker and its kernel-held reservation retire.
            self.settle(self.start("other", "--pool-mib=96"))
            self.idle()
        self.settle(self.start("saved", "--pool-mib=96"))
        self.assertNotEqual(self.pins["saved"], trusted)

    def test_duplicate_receipt_cancel_and_recover(self):
        self.settle(self.start("saved"))
        holder = self.start("other", "--pool-mib=192")
        for _ in range(3):
            job = self.start("saved", kind="duplicate")
            self.submit(job)
            self.verify(job, duplicate=True)
            job = self.start("saved", kind="cancel")
            self.submit(job, "a" * 850)
            self.verify(job, 5)
            self.assertEqual(status("pool")["active"], 1)
        self.settle(holder)
        self.settle(self.start("saved"))


if __name__ == "__main__":
    if sys.argv[2:3] == ["controller"]:
        controller()
    else:
        unittest.main(argv=[sys.argv[0]], verbosity=2)
