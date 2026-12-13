#!/usr/bin/env python3
"""Exercise SWIG smart pointers across repeated Script plugin reloads in a running hub."""

import html
import os
from pathlib import Path
import socket
import tempfile
import time

from test_extension_plugins import ADCClient, BIN, free_port, start_hub, stop_hub


def wait_for_events(path: Path, expected: str) -> None:
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if path.exists() and path.read_text() == expected:
            return
        time.sleep(0.02)
    actual = path.read_text() if path.exists() else ""
    raise AssertionError(f"Lua lifecycle events {actual!r}, expected {expected!r}")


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
        '<Script>lifecycle.lua</Script></Engine></ScriptPlugin>'
    )
    events = directory / "events.txt"
    extension = "dll" if os.name == "nt" else "so"
    (directory / "lifecycle.lua").write_text(
        f"""package.cpath = [[{BIN.as_posix()}/?.{extension};]] .. package.cpath
local hub = require("luadchpp")
local cm = hub.getCM()
assert(cm:getStartTime() > 0 and cm:getUpTime() >= 0)
local function event(label)
    local f = assert(io.open([[{events.as_posix()}]], "a"))
    f:write(label)
    f:close()
end
-- Hold shared ownership and a registered callback through Lua state destruction.
servers = {{}}
for i = 1, 512 do servers[i] = hub.ServerInfo_create() end
connected = cm:signalConnected():connect(function() end)
function loaded() event("L") end
function unloaded() event("U") end
"""
    )
    process = start_hub(directory, port)
    try:
        wait_for_events(events, "L")
        client = ADCClient(port, ("BASE", "TIGR"))
        try:
            for cycle in range(1, 21):
                client.send(f"BMSG {client.sid} +reload")
                wait_for_events(events, "LU" * cycle + "L")
                # Deliver a signal after teardown so a stale Lua callback would be exercised.
                with socket.create_connection(("127.0.0.1", port), timeout=3) as probe:
                    probe.sendall(b"HSUP ADBASE ADTIGR\n")
                    with probe.makefile("rb") as response:
                        assert response.readline().startswith(b"ISUP ")
            # A failed reload must never leave the daemon serving clients
            # with its configured scripts missing.
            (directory / "lifecycle.lua").write_text("error('reload failed')")
            client.send(f"BMSG {client.sid} +reload")
            assert process.wait(timeout=5) == 0
            wait_for_events(events, "LU" * 21)
        finally:
            client.close()
    finally:
        stop_hub(process)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        run(Path(directory))
    print("Lua reload, failure shutdown and SWIG ownership tests passed")
