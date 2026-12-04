"""Check the stock access script's version banner and +info on a loopback hub."""

import json
import os
from pathlib import Path
import socket
import sys
import tempfile
import xml.etree.ElementTree as ET

from test_extension_plugins import BIN, ROOT, free_port, start_hub, stop_hub


def expected_host():
    if os.name == "nt":
        import winreg

        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Microsoft\Windows NT\CurrentVersion") as key:
            build = winreg.QueryValueEx(key, "CurrentBuildNumber")[0]
        version = sys.getwindowsversion()
        return f"(NT {version.major}.{version.minor}.{build})"
    host = os.uname()
    return f"{host.sysname} {host.release} ({host.machine})"


def check_login(directory, enabled):
    scripts = BIN / "Scripts"
    if not (scripts / "access.lua").is_file():
        scripts = ROOT / "plugins/Script/examples"
    port = free_port()
    config = ET.Element("ADCHubPlusPlus")
    ET.SubElement(ET.SubElement(config, "Servers"), "Server", Port=str(port), BindAddress="127.0.0.1")
    plugins = ET.SubElement(config, "Plugins", Path=str(BIN) + os.sep)
    ET.SubElement(plugins, "Plugin").text = "Script"
    ET.ElementTree(config).write(directory / "adchpp.xml")
    plugin = ET.Element("ScriptPlugin")
    engine = ET.SubElement(plugin, "Engine", language="lua", scriptPath=str(scripts) + os.sep)
    ET.SubElement(engine, "Script").text = "access.lua"
    ET.ElementTree(plugin).write(directory / "Script.xml")
    if not enabled:
        (directory / "settings.txt").write_text(json.dumps({"sendversion": 0}))
    env = dict(os.environ, LUA_PATH=f"{scripts.as_posix()}/?.lua;{BIN.as_posix()}/lua/?.lua;;")
    hub = start_hub(directory, port, env)
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=5) as client, client.makefile("rb") as stream:
            def read():
                line = stream.readline()
                assert line, "hub closed the connection"
                return line.decode().rstrip().replace(r"\s", " ")

            client.sendall(b"HSUP ADBASE ADTIGR\n")
            assert read().startswith("ISUP ")
            sid_line = read()
            assert sid_line.startswith("ISID ")
            sid = sid_line.split()[1]
            # PID = bytes 0 through 23. CID = Tiger(PID), both in ADC base32.
            identity = "PDAAAQEAYEAUDAOCAJBIFQYDIOB4IBCEQTCQKRMFY IDW6AIUW3CLDF6OGHNVE4JPDDJ2P74IWRCF2O36TA"
            client.sendall(f"BINF {sid} NIHostTest {identity}\n".encode())
            login = []
            while not (line := read()).startswith("BINF " + sid + " "):
                login.append(line)
            banners = [line for line in login if "This hub is running " in line]
            assert len(banners) == int(enabled), login
            host = expected_host()
            if enabled:
                assert host in banners[0], banners[0]
                print(banners[0])
            else:
                assert all(host not in line for line in login), login
            client.sendall(f"BMSG {sid} +info\n".encode())
            while "Hub uptime:" not in (info := read()):
                pass
            assert ("Hub version:" in info) == enabled, info
            assert (host in info) == enabled, info
    finally:
        stop_hub(hub)


if __name__ == "__main__":
    for enabled in (True, False):
        with tempfile.TemporaryDirectory() as temp:
            check_login(Path(temp), enabled)
    print("Login and +info passed with sendversion on and off")
