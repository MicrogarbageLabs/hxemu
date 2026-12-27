#!/usr/bin/env python3
"""tools/dap_smoke.py HXEMU_DAP -- hxemu-dap over a real pipe, with the requests
hxide's debugger sends lldb-dap, in its order: initialize, launch, a breakpoint,
configurationDone, the stop, its stack and variables, continue to the exit.
Uses tests/fw/tick.elf and tests/fw/hello.elf, and the stand-in Arduino core in
tests/arduino for a launch by FQBN. Exits non-zero on a failure."""
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class Client:
    def __init__(self, exe):
        self.p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.seq = 0
        self.pending = []

    def send(self, command, **args):
        self.seq += 1
        body = json.dumps({"seq": self.seq, "type": "request", "command": command, "arguments": args}).encode()
        self.p.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        self.p.stdin.flush()
        return self.seq

    def read(self):
        length = None
        while True:
            line = self.p.stdout.readline()
            if not line:
                raise SystemExit("dap_smoke: the adapter closed its output")
            if line in (b"\r\n", b"\n"):
                break
            if line.lower().startswith(b"content-length:"):
                length = int(line.split(b":")[1])
        return json.loads(self.p.stdout.read(length))

    def wait(self, kind, name):
        """the next response to name, or event name; output events are printed"""
        while True:
            m = self.read()
            if m["type"] == "event" and m["event"] == "output":
                sys.stdout.write("  | " + m["body"]["output"])
            key = m.get("command") if m["type"] == "response" else m.get("event")
            if m["type"] == kind and key == name:
                return m


def check(cond, what):
    if not cond:
        raise SystemExit("dap_smoke: FAILED: " + what)
    print("ok   " + what)


def main():
    exe = sys.argv[1]
    c = Client(exe)
    c.send("initialize", clientID="hxide", adapterID="lldb", linesStartAt1=True, pathFormat="path")
    check(c.wait("response", "initialize")["success"], "initialize")
    c.send("launch", program=os.path.join(ROOT, "tests/fw/tick.elf"), cwd=ROOT, args=[], env=[], initCommands=[], stopOnEntry=False)
    check(c.wait("response", "launch")["success"], "launch tick.elf")
    c.wait("event", "initialized")
    c.send("setBreakpoints", source={"path": os.path.join(ROOT, "fw/tick.c")}, breakpoints=[{"line": 24}])
    r = c.wait("response", "setBreakpoints")
    check(r["body"]["breakpoints"][0]["verified"], "breakpoint on fw/tick.c:24 verified")
    c.send("configurationDone")
    c.wait("response", "configurationDone")
    s = c.wait("event", "stopped")
    check(s["body"]["reason"] == "breakpoint", "stopped at the breakpoint")
    c.send("stackTrace", threadId=1)
    f = c.wait("response", "stackTrace")["body"]["stackFrames"]
    check(f[0]["name"] == "main" and f[0]["line"] == 24 and f[0]["source"]["path"] == os.path.join(ROOT, "fw/tick.c"),
          "top frame main at fw/tick.c:24 (%s:%s)" % (f[0]["source"]["path"], f[0]["line"]))
    c.send("scopes", frameId=0)
    scopes = c.wait("response", "scopes")["body"]["scopes"]
    c.send("variables", variablesReference=scopes[2]["variablesReference"])
    g = {v["name"]: v["value"] for v in c.wait("response", "variables")["body"]["variables"]}
    check(g.get("ticks") == "10 (0x0A)", "global ticks is 10 (%s)" % g.get("ticks"))
    c.send("evaluate", expression="TCCR0B", context="watch")
    check(c.wait("response", "evaluate")["body"]["result"] == "0x03", "TCCR0B is 0x03")
    c.send("next", threadId=1)
    c.wait("event", "stopped")
    c.send("pause", threadId=1)
    c.send("disconnect")
    c.wait("response", "disconnect")
    c.p.wait(5)
    check(c.p.returncode == 0, "the adapter exits after disconnect")

    c = Client(exe)
    c.send("initialize", clientID="hxide", adapterID="lldb")
    c.wait("response", "initialize")
    c.send("launch", program="tests/fw/hello.elf", cwd=ROOT, args=[], stopOnEntry=False)
    c.wait("response", "launch")
    c.send("configurationDone")
    e = c.wait("event", "exited")
    check(e["body"]["exitCode"] == 0, "hello.elf ran to the end of main and exited 0")
    c.send("disconnect")
    c.p.wait(5)

    # an Arduino board by FQBN, from the stand-in core in tests/arduino (relative to cwd)
    c = Client(exe)
    c.send("initialize", clientID="hxide", adapterID="lldb")
    c.wait("response", "initialize")
    c.send("launch", program="tests/fw/tick.elf", cwd=ROOT, stopOnEntry=True,
           args=["--fqbn", "arduino:avr:uno", "--arduino", "tests/arduino"])
    r = c.wait("response", "launch")
    check(r["success"], "launch with --fqbn arduino:avr:uno (%s)" % r.get("message", "ok"))
    c.send("configurationDone")
    s = c.wait("event", "stopped")
    c.send("evaluate", expression="PC", context="watch")
    pc = c.wait("response", "evaluate")["body"]["result"]
    check(s["body"]["reason"] == "entry" and pc == "0x0000", "stopped on entry at the sketch's start, past the bootloader (%s)" % pc)
    c.send("disconnect")
    c.p.wait(5)
    print("dap_smoke: all good")


main()
