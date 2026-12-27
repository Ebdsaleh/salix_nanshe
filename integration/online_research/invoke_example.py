#!/usr/bin/env python3
"""Executable example of the "online_research" extension invocation, for Nanshe Core.

usage: invoke_example.py PATH_TO_nanshe-ext-online-research-fixture

Runs every operation against the SYNTHETIC fixture build (no network) and asserts the
results. `invoke()` is the whole calling convention: an argument vector without a shell,
the user's message on stdin, progress on stderr, one JSON object on stdout.
"""
import json
import signal
import subprocess
import sys
import tempfile
import time


STATE = tempfile.mkdtemp(prefix="nanshe-ext-state-")


def invoke(binary, args, text="", timeout=130):
    done = subprocess.run([binary, "--state", STATE, "--", *args], input=text.encode("utf-8"),
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
    result = json.loads(done.stdout.decode("utf-8"))
    assert result["exit_code"] == done.returncode, (result, done.returncode)
    return result, done.stderr.decode("utf-8", "replace")


def show(title, args, text, result, log):
    print(f"\n=== {title}\n$ online_research -- {' '.join(args)}" + (f"   <<< {text!r}" if text else ""))
    if log:
        print(log.rstrip())
    print(json.dumps(result, indent=1)[:int(__import__("os").environ.get("DEMO_CHARS", "2200"))])


def main(binary):
    question = "Nanshe, what's the latest SDL release, and what changed?"
    research = ["research", "--query-stdin", "--allow-online"]

    def step(title, args, text=""):
        result, log = invoke(binary, args, text)
        show(title, args, text, result, log)
        return result, log

    r, _ = step("disabled by default: refused", research, question)
    assert (r["status"], r["exit_code"]) == ("refused", 2)
    r, _ = step("operator enables the extension", ["enable"])
    assert r["ok"]

    r, _ = step("describe", ["describe"])
    assert r["extension"] == "online_research" and r["online_default"] is False

    r, _ = step("route (no network)", ["route", "--query-stdin"], question)
    assert r["research"] is True

    r, log = step("offline refusal (no --allow-online)", ["research", "--query-stdin"], question)
    assert (r["status"], r["outcome"], r["sources"]) == ("held", "offline", [])
    assert "dns_lookups=0 connections=0" in log

    r, _ = step("online research", research, question)
    assert r["ok"] and r["sources"][0]["url"].startswith("https://") and r["synthetic"] is True
    synthesis = r["synthesis"]
    assert synthesis["allowed_citations"] == [1] and "9.9.9" in synthesis["prompt"]
    assert len(synthesis["prompt"].encode("utf-8")) <= 1024   # fits a resident submit
    # Core now runs synthesis["prompt"] through ITS inference, then checks the reply:
    numbers = ",".join(map(str, synthesis["allowed_citations"]))
    r, _ = step("check a cited reply", ["check", "--sources", numbers, "--answer-stdin"],
                "The fixture lists 9.9.9 [1].")
    assert r["outcome"] == "citations-valid"
    r, _ = step("check an unsupported reply", ["check", "--sources", numbers, "--answer-stdin"],
                "It is version 42 [7].")
    assert (r["status"], r["outcome"]) == ("held", "citations-invalid")

    r, _ = step("empty results", research, "what is the latest zorpflux release?")
    assert (r["status"], r["outcome"], r["sources"], r["answer"]) == ("held", "no-results", [], "")

    r, _ = step("deadline cancels", [*research, "--deadline-ms", "400"], "latest slowpoke release?")
    assert (r["status"], r["outcome"], r["sources"]) == ("held", "cancelled", [])

    if sys.platform != "win32":     # Core's Stop: signal the running invocation
        process = subprocess.Popen([binary, "--state", STATE, "--", *research], stdin=subprocess.PIPE,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        process.stdin.write(b"latest slowpoke release?")
        process.stdin.close()
        assert b"reading" in process.stderr.readline() + process.stderr.readline()
        started = time.monotonic()
        process.send_signal(signal.SIGINT)
        output = process.stdout.read()
        process.wait(timeout=10)
        r = json.loads(output)
        show("caller cancel (SIGINT)", research, "latest slowpoke release?", r, "")
        assert (process.returncode, r["outcome"]) == (2, "cancelled") and time.monotonic() - started < 3

    r, _ = step("recovery: next invocation is unaffected", research, question)
    assert r["ok"]
    # Composite questions use several searches and sources (payload nanshe.online-research/2).
    composite = ("Compare SDL2 and SDL3, explain their important API differences, and identify "
                 "which changes could affect an existing SDL2 game.")
    r, log = step("composite: offline sends nothing", ["research", "--query-stdin"], composite)
    assert r["outcome"] == "offline" and "dns_lookups=0 connections=0" in log
    r, _ = step("composite: investigate", research, composite)
    assert r["payload"] == "nanshe.online-research/2" and r["ok"] and len(r["queries"]) == 4
    assert len(r["sources"]) == 4 and len({s["url"] for s in r["sources"]}) == 4 and r["duplicates"] >= 1
    assert all(s["sha256"] and s["retrieved"] and s["url"].startswith("https://") for s in r["sources"])
    assert {c["topic"] for c in r["conflicts"]} == {"latest version of SDL3", "status in SDL3 of SDL_FixtureCopy()"}
    assert r["follow_up"]["performed"] and len(r["follow_up"]["queries"]) <= 2 and r["gaps"] == []
    r, _ = step("composite: follow-up fills a gap", research,
                "Compare SDL2 and SDL3 and identify migration impact for an existing game.")
    assert r["follow_up"]["reason"] == "missing: migration impact" and r["gaps"] == []
    r, _ = step("composite: missing evidence is stated", research, "Compare SDL2 and SDL3 performance.")
    assert r["ok"] and r["gaps"] == ["performance"]
    r, _ = step("composite: listed aspects get a coverage record each", research,
                "Compare SDL2 and SDL3 in rendering, input handling, API compatibility and migration requirements.")
    moved = {c["need"]: (c["before"], c["after"]) for c in r["coverage"]}
    assert moved["input handling"] == ("missing", "supported-by-source")
    assert moved["migration requirements"] == ("missing", "missing") and r["gaps"] == ["migration requirements"]
    assert moved["API compatibility"] == ("conflicting", "conflicting")
    used = {x["url"].rsplit("/", 1)[1]: x["reason"] for x in r["selection"]}
    assert used["SDL3_rendering_mirror"] == "duplicate-text" and used["Bread"] == "off-topic"
    assert "source-budget" in used.values()
    listed = "rendering, input handling, API compatibility and migration requirements"
    expected = {c["need"]: c["after"] for c in r["coverage"]}
    for phrasing in (f"SDL2 vs SDL3: {listed}", f"How do SDL2 and SDL3 differ in {listed}?",
                     f"What are the differences in {listed} between SDL2 and SDL3?"):
        r, _ = step("composite: another phrasing, same parts", research, phrasing)
        assert {c["need"]: c["after"] for c in r["coverage"]} == expected
    r, _ = step("composite: pros and cons implies its own aspects", research, "Pros and cons of SDL2 and SDL3")
    moved = {c["need"]: (c["origin"], c["after"]) for c in r["coverage"]}
    assert moved["advantages"] == ("implicit", "supported-by-source") and moved["drawbacks"] == ("implicit", "missing")
    r, _ = step("composite: nothing found", research, "Compare ZorpLib and FlubLib licensing.")
    assert not r["ok"] and r["sources"] == []
    if sys.platform != "win32":
        process = subprocess.Popen([binary, "--state", STATE, "--", *research], stdin=subprocess.PIPE,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        process.stdin.write(b"Compare SDL2 and SDL3 performance slowly.")
        process.stdin.close()
        assert b"searching" in process.stderr.readline()
        started = time.monotonic()
        process.send_signal(signal.SIGINT)
        r = json.loads(process.stdout.read())
        process.wait(timeout=10)
        show("composite: cancel in flight", research, "... performance slowly.", r, "")
        assert (process.returncode, r["outcome"], r["sources"]) == (2, "cancelled", [])
        assert time.monotonic() - started < 3

    r, _ = step("invalid request", ["research", "--allow-online"])
    assert (r["status"], r["outcome"]) == ("error", "invalid-request")
    r, _ = step("credential-like text is not sent", research, "my password is hunter2, latest news?")
    assert r["outcome"] == "refused-sensitive"
    r, _ = step("operator disables again", ["disable"])
    r, _ = step("disabled: refused", research, question)
    assert r["status"] == "refused"
    print("\nPASS online_research invocation example")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
