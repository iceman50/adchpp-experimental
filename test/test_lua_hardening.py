#!/usr/bin/env python3
# Copyright (C) 2026 iceman50
# Licensed under GPL-3.0-or-later.

"""Lua behavior: handler errors fail closed, and json.lua decodes escapes correctly."""

import html
import os
from pathlib import Path
import socket
import tempfile
import time

from test_extension_plugins import ADCClient, BIN, ROOT, free_port, start_hub, stop_hub

EXAMPLES = ROOT / "plugins" / "Script" / "examples"


def wait_for(path: Path) -> str:
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if path.exists() and path.read_text().endswith("done\n"):
            return path.read_text()
        time.sleep(0.02)
    raise AssertionError("the Lua test script did not finish: %r" % (path.read_text() if path.exists() else ""))


def run(directory: Path) -> None:
    port = free_port()
    plugin_path = html.escape(str(BIN) + os.sep, quote=True)
    (directory / "adchpp.xml").write_text(
        f'<ADCHubPlusPlus><Settings><Log type="int">0</Log></Settings>'
        f'<Servers><Server Port="{port}" BindAddress="127.0.0.1"/></Servers>'
        f'<Plugins Path="{plugin_path}"><Plugin>Script</Plugin></Plugins></ADCHubPlusPlus>'
    )
    (directory / "Script.xml").write_text(
        f'<ScriptPlugin><Engine language="lua" scriptPath="{html.escape(str(directory), quote=True)}">'
        '<Script>checks.lua</Script></Engine></ScriptPlugin>'
    )
    results = directory / "results.txt"
    extension = "dll" if os.name == "nt" else "so"
    (directory / "checks.lua").write_text(
        f"""package.cpath = [[{BIN.as_posix()}/?.{extension};]] .. package.cpath
package.path = [[{EXAMPLES.as_posix()}/?.lua;]] .. package.path
local hub = require("luadchpp")
local json = require("json")
local cm = hub.getCM()

local function hex(s) return (s:gsub(".", function(c) return string.format("%02x", c:byte()) end)) end
local f = assert(io.open([[{results.as_posix()}]], "w"))
f:write("accent ", hex(json.decode('"caf\\\\u00e9"')), "\\n")
f:write("emoji ", hex(json.decode('"\\\\ud83d\\\\ude00"')), "\\n")
f:write("escapes ", hex(json.decode('"a\\\\nb\\\\"c"')), "\\n")
f:write("number ", tostring(json.decode('[1.5e2]')[1]), "\\n")
f:write("bad-escape ", tostring((pcall(json.decode, '"bad \\\\q"'))), "\\n")
f:write("lone-surrogate ", tostring((pcall(json.decode, '"\\\\ud83d"'))), "\\n")
f:write("encode ", json.encode("a\\1b"), "\\n")
f:write("done\\n")
f:close()

-- A handler that raises an error must not let the command through.
failing = cm:signalReceive():connect(function(entity, cmd, ok)
    if cmd:getCommand() == hub.AdcCommand_CMD_MSG and cmd:toString():find("boom", 1, true) then
        error("handler failure")
    end
end)
"""
    )
    process = start_hub(directory, port)
    try:
        output = wait_for(results)
        lines = dict(line.split(" ", 1) for line in output.splitlines() if " " in line)
        assert lines["accent"] == "636166c3a9", lines["accent"]
        assert lines["emoji"] == "f09f9880", lines["emoji"]
        assert lines["escapes"] == "610a62" + "2263", lines["escapes"]
        assert lines["number"] == "150", lines["number"]
        assert lines["bad-escape"] == "false", lines["bad-escape"]
        assert lines["lone-surrogate"] == "false", lines["lone-surrogate"]
        assert lines["encode"] == '"a\\u0001b"', lines["encode"]

        sender = ADCClient(port, ("BASE", "TIGR"), "sender")
        receiver = ADCClient(port, ("BASE", "TIGR"), "receiver")
        try:
            sender.until(lambda line: line.startswith("BINF " + sender.sid + " "))
            receiver.until(lambda line: line.startswith("BINF " + receiver.sid + " "))
            sender.send(f"BMSG {sender.sid} boom")
            sender.send(f"BMSG {sender.sid} hello")
            seen = []
            while True:
                line = receiver.until(lambda line: line.startswith("BMSG "))
                seen.append(line)
                if line.endswith("hello"):
                    break
            assert not any(line.endswith("boom") for line in seen), seen
        finally:
            sender.close()
            receiver.close()
    finally:
        stop_hub(process)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        run(Path(directory))
    print("Lua error handling and JSON decoding tests passed")
