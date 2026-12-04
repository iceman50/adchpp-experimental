#!/usr/bin/env python3
"""Exercise nickname classification and the Lua clock API against a built hub.

Usage: python test/test_nick_and_clock.py path-to-bin (requires Script and luadchpp).
"""

from contextlib import closing
import html
import os
from pathlib import Path
import tempfile
import time

from test_extension_plugins import ADCClient, BIN, free_port, start_hub, stop_hub


def run(directory: Path) -> None:
    port = free_port()
    plugins = html.escape(str(BIN) + os.sep, quote=True)
    (directory / "adchpp.xml").write_text(
        f'<ADCHubPlusPlus><Servers><Server Port="{port}" BindAddress="127.0.0.1"/></Servers>'
        f'<Plugins Path="{plugins}"><Plugin>Script</Plugin></Plugins></ADCHubPlusPlus>',
        encoding="utf-8",
    )
    path = html.escape(str(directory), quote=True)
    (directory / "Script.xml").write_text(
        f'<ScriptPlugin><Engine language="lua" scriptPath="{path}">'
        '<Script>clock.lua</Script></Engine></ScriptPlugin>', encoding="utf-8",
    )
    (directory / "clock.lua").write_text(
        f'package.cpath = [[{BIN.as_posix()}/?.dll;{BIN.as_posix()}/?.so;]] .. package.cpath\n'
        f'package.path = [[{BIN.as_posix()}/lua/?.lua;]] .. package.path\n'
        'assert(require("lfs").currentdir())\n'
        'assert(require("mime").b64("abc") == "YWJj")\n'
        'assert(require("socket").gettime() > 0)\n'
        'require("luadchpp")\n'
        'local cm = luadchpp.getCM()\n'
        'local first = cm:getUpTime()\n'
        'luadchpp.getSM():addJob_str("00:00:01.100", function()\n'
        '  local f = assert(io.open(scriptPath .. "/clock.tmp", "w"))\n'
        '  f:write(cm:getStartTime(), " ", first, " ", cm:getUpTime())\n'
        '  f:close()\n'
        '  assert(os.rename(scriptPath .. "/clock.tmp", scriptPath .. "/clock.txt"))\n'
        'end)\n', encoding="utf-8",
    )
    # UTC+2 distinguishes the legacy local epoch from Unix seconds on a UTC host.
    env = dict(os.environ, LC_CTYPE="C", LC_ALL="C", TZ="UTC-2")
    earliest_start = int(time.time())
    process = start_hub(directory, port, env=env)
    latest_start = int(time.time())
    try:
        for nickname, accepted in [
            ("Hub123", True),
            ("Hub\u2100", True),
            ("Hub\u00ad", False),
            ("Hub\\sName", False),
            ("Hub\U00012100", False),  # Truncation to 16 bits would yield allowed U+2100.
        ]:
            with closing(ADCClient(port, ("BASE", "TIGR"), nickname)) as client:
                if accepted:
                    inf = client.until(lambda line: line.startswith("BINF " + client.sid))
                    assert "NI" + nickname in inf.split(), inf
                else:
                    client.until(lambda line: line.startswith("ISTA 221 "))

        result = directory / "clock.txt"
        deadline = time.monotonic() + 8
        while not result.exists() and time.monotonic() < deadline:
            time.sleep(0.05)
        assert result.exists(), "Lua clock callback did not run"
        start, first_uptime, next_uptime = map(int, result.read_text().split())
        assert earliest_start + 7200 <= start <= latest_start + 7200, start
        assert next_uptime > first_uptime >= 0, (first_uptime, next_uptime)
    finally:
        stop_hub(process)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(tmp))
    print("Nickname and clock tests passed")
