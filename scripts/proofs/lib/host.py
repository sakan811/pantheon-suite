# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# What the proofs share: a program or plugin of the repository built from the source as it is, a file of sound, and Olympus' server to talk to.
# Not a proof: a proof is a file of the folder above, which finds this one by its own path.
import array
import json
import os
import struct
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
RATE = 48000


def built(folder, targets, path):
    """The program or plugin at `path` in the module's build folder, brought up to date."""
    r = subprocess.run([ROOT + "/scripts/build.sh", "--fast", os.path.basename(folder)] + targets, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    if r.returncode: raise SystemExit(r.stdout[-1500:] + "\n%s does not build" % folder)
    return os.path.join(ROOT, folder, "build-fast", path)


def save(path, x):
    data = array.array("f", (v for s in x for v in (s, s))).tobytes()
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 3, 2, RATE, RATE * 8, 8, 32) + b"data" + struct.pack("<I", len(data)) + data)


class Server:
    """OlympusMcp with settings of its own in `folder`, and the plugins of `paths` beside the suite's installed ones, which it may prefer."""
    def __init__(self, program, folder, paths, **env):
        self.log = open(folder + "/log.txt", "wb")
        self.p = subprocess.Popen([program], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log, env=dict(os.environ, OLYMPUS_SETTINGS=folder + "/settings.xml", OLYMPUS_PLUGIN_PATH=";".join(paths), **env))
        self.rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "proof", "version": "1"}})

    def rpc(self, method, params):
        self.p.stdin.write((json.dumps({"jsonrpc": "2.0", "id": 1, "method": method, "params": params}) + "\n").encode())
        self.p.stdin.flush()
        for line in self.p.stdout:
            if (m := json.loads(line)).get("id") == 1: return m
        raise SystemExit("the server ended at %s" % method)

    def call(self, tool, **arguments):
        """The tool's answer; a refusal ends the proof."""
        m = self.rpc("tools/call", {"name": tool, "arguments": arguments})
        if "error" in m or m["result"].get("isError"): raise SystemExit("%s: %s" % (tool, json.dumps(m)[:500]))
        text = m["result"]["content"][0].get("text", "")   # a second one is the number of the answer, to cite
        try: return json.loads(text)
        except ValueError: return text

    def __enter__(self): return self

    def __exit__(self, *_):
        self.p.stdin.close()
        try: self.p.wait(20)
        except subprocess.TimeoutExpired: self.p.kill()
        self.log.close()
