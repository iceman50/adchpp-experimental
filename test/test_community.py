"""Exercise the packaged community commands over ADC. Uses GnuPG for ADC Tiger authentication."""

import base64
from contextlib import ExitStack, contextmanager
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time
import xml.etree.ElementTree as ET

from test_extension_plugins import BIN, ROOT, free_port, start_hub, stop_hub


def tiger(data, work):
    gpg = shutil.which("gpg")
    if not gpg and os.name == "nt":
        gpg = Path(os.environ["ProgramFiles"]) / "Git/usr/bin/gpg.exe"
    result = subprocess.run([gpg or "gpg", "--homedir", ".", "--no-options", "--batch", "--print-md", "TIGER"],
                            cwd=work, input=data, capture_output=True, check=True)
    return base64.b32encode(bytes.fromhex(result.stdout.decode())).decode().rstrip("=")


class Client:
    def __init__(self, stack, port, work, nick, operator=False, password=None):
        self.socket = stack.enter_context(socket.create_connection(("127.0.0.1", port), timeout=4))
        self.stream = stack.enter_context(self.socket.makefile("rb"))
        self.send("HSUP ADBASE ADTIGR")
        self.sid = self.until("ISID ")[-1].split()[1]
        pid = (b"O" if operator else b"G") * 24
        self.send(f"BINF {self.sid} NI{nick} PD{base64.b32encode(pid).decode().rstrip('=')} "
                  f"ID{tiger(pid, work)} SL4 FS0")
        if operator or password is not None:
            challenge = self.until("IGPA ")[-1].split()[1]
            salt = base64.b32decode(challenge + "=" * (-len(challenge) % 8))
            self.send("HPAS " + tiger((password or b"test-password") + salt, work))
        self.login = self.until("Type +start")

    def send(self, text):
        self.socket.sendall((text + "\n").encode())

    def until(self, needle):
        seen = []
        for _ in range(100):
            try:
                raw = self.stream.readline()
            except (OSError, TimeoutError) as exc:
                raise AssertionError((needle, seen)) from exc
            assert raw, (needle, seen)
            line = raw.decode().rstrip().replace(r"\s", " ")
            seen.append(line)
            if needle in line:
                return seen
        raise AssertionError((needle, seen))

    def command(self, text, expect):
        self.send(f"BMSG {self.sid} " + text.replace("\\", "\\\\").replace(" ", r"\s"))
        return self.until(expect)


@contextmanager
def running(directory, port, scripts):
    env = dict(os.environ, LUA_PATH=f"{scripts.as_posix()}/?.lua;{BIN.as_posix()}/lua/?.lua;;")
    process = start_hub(directory, port, env)
    try:
        yield
    finally:
        stop_hub(process)


def run(directory):
    port = free_port()
    packaged = (BIN / "Scripts/community.lua").is_file()
    scripts = directory / "Scripts"
    shutil.copytree(BIN / "Scripts" if packaged else ROOT / "plugins/Script/examples", scripts)
    (scripts / "FL_DataBase").mkdir(exist_ok=True)
    config = ET.Element("ADCHubPlusPlus")
    ET.SubElement(ET.SubElement(config, "Servers"), "Server", Port=str(port), BindAddress="127.0.0.1")
    ET.SubElement(ET.SubElement(config, "Plugins", Path=str(BIN) + os.sep), "Plugin").text = "Script"
    ET.ElementTree(config).write(directory / "adchpp.xml")
    plugin = ET.parse((BIN / "config" if packaged else ROOT / "etc") / "Script.xml")
    plugin.find("Engine").set("scriptPath", str(scripts) + os.sep)
    ET.SubElement(plugin.find("Engine"), "Script").text = "auth_observer.lua"
    (scripts / "auth_observer.lua").write_text("""
local hub = require("luadchpp")
auth_observer = hub.getCM():signalState():connect(function(entity)
    if entity:getField("NI") == "Operator" then
        local state = entity:getState()
        if state == hub.Entity_STATE_VERIFY or state == hub.Entity_STATE_NORMAL then
            local f = assert(io.open(hub.Util_getCfgPath() .. "auth-states.txt", "a"))
            f:write(state == hub.Entity_STATE_NORMAL and "normal" or "verify", " ",
                    tostring(entity:isSet(hub.Entity_FLAG_REGISTERED)), " ",
                    tostring(entity:isSet(hub.Entity_FLAG_OP)), "\\n")
            f:close()
        end
    end
end)
""")
    plugin.write(directory / "Script.xml")
    (directory / "users.txt").write_text(json.dumps([{"nick": "Operator", "password": "test-password", "level": 5}]))
    data = directory / "community.json"
    with running(directory, port, scripts), ExitStack() as clients:
        guest = Client(clients, port, directory, "Member")
        op = Client(clients, port, directory, "Operator", True)
        assert (directory / "auth-states.txt").read_text().splitlines() == ["verify false false", "normal true true"]
        guest.command("+start", "Getting started")
        conn = guest.command("+myconnection", "Hub connection: IPv4")[-1]
        assert "127.0.0.1" in conn and "Free upload slots: 0" in conn, conn
        guest.command("+modqueue", "for operators")
        guest.command("+maint in 10m denied", "Only operators")
        guest.command("+maint", "No maintenance")
        op.command("+maint in 30m Hub upgrade", "30 minutes: Hub upgrade")
        guest.until("30 minutes: Hub upgrade")
        # Make the staged file unwritable to verify a failed save does not consume an ID or cooldown.
        data.with_suffix(".json.new").mkdir()
        guest.command("+report AbsentNick first attempt", "Could not save")
        data.with_suffix(".json.new").rmdir()
        guest.command("""+report AbsentNick private evidence: member's "quoted" message""", "Report #1 received")
        assert json.loads(data.read_text())["reports"][0]["reason"] == """private evidence: member's "quoted" message"""
        guest.command("+report AbsentNick again", "five minutes")
        lines = op.command("+test", "Test ok")
        assert not any("private evidence" in line for line in lines), lines
        history = guest.command("+history 10", "Displaying the last")[-1]
        assert "private evidence" not in history, history
        op.command("+modqueue", "#1 AbsentNick - unclaimed")
        op.command("+modqueue claim 1", "Updated report #1")
        op.command("+modqueue note 1 Called member", "Updated report #1")

    with running(directory, port, scripts), ExitStack() as clients:
        guest = Client(clients, port, directory, "Member")
        assert "Hub upgrade" in guest.login[-1], guest.login
        guest.command("+report AbsentNick repeated", "five minutes")
        op = Client(clients, port, directory, "Operator", True)
        detail = op.command("+modqueue show 1", "Report #1 by Member")[-1]
        assert all(fragment in detail for fragment in ("member's \"quoted\" message", "Assigned to: Operator", "Called member"))
        op.command("+modqueue close 1", "Updated report #1")
        op.command("+modqueue", "No open reports")
        op.command("+maint cancel", "maintenance cancelled")
        guest.command("+maint", "No maintenance")

        # A live grant must require authentication. A live revocation must
        # take effect on the existing connection and survive a restart.
        reply = op.command("+regnick Member member-secret 3", "successfully registered")
        listing = op.command("+listregs Member", "Nick: Member")
        assert "member-secret" not in "".join(reply + listing)
        while guest.stream.readline():
            pass
        member = Client(clients, port, directory, "Member", password=b"member-secret")
        member.command("+modqueue", "No open reports")
        op.command("+regnick Member", "has been un-registered")
        member.command("+modqueue", "for operators")

    # Resume a notice just before its five-minute reminder, without waiting half an hour.
    snapshot = json.loads(data.read_text())
    snapshot["maintenance"] = {"due": int(time.time()) + 304, "text": "reminder test"}
    data.write_text(json.dumps(snapshot))
    with running(directory, port, scripts), ExitStack() as clients:
        guest = Client(clients, port, directory, "Member")
        guest.socket.settimeout(15)
        guest.until("5 minutes: reminder test")
    snapshot["maintenance"]["due"] = int(time.time()) - 1
    data.write_text(json.dumps(snapshot))
    with running(directory, port, scripts), ExitStack() as clients:
        guest = Client(clients, port, directory, "Member")
        assert "reminder test" not in guest.login[-1]
        guest.command("+maint", "No maintenance")

    # The previous save remains readable if the primary is damaged.
    data.with_suffix(".json.tmp").write_bytes(data.read_bytes())
    data.write_text("{")
    with running(directory, port, scripts), ExitStack() as clients:
        op = Client(clients, port, directory, "Operator", True)
        op.command("+modqueue show 1", "Closed by: Operator")
        assert json.loads(data.read_text())["last_id"] == 1


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        run(Path(temp))
    print("Community login, permissions, private reporting, persistence and maintenance reminders passed")
