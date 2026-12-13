#!/usr/bin/env python3
# Copyright (C) 2026 iceman50
# Licensed under GPL-3.0-or-later.

"""First-time setup scripts: windows/Setup.ps1 and linux/setup.sh.

* The native wizard writes a configuration that the real hub starts with
  (TLS, IPv4 + IPv6, HBRI, scripts) and the generated administrator can log in
  and validate the secondary address in both directions.
* Both wizards produce the same configuration for the same answers.
* The IP helper reaches the right verdict for different networks.
* Bad answers are rejected before anything is written; reruns make backups.
"""

from __future__ import annotations

import base64
import json
import os
from pathlib import Path
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_community import tiger  # noqa: E402
from test_extension_plugins import BIN, ROOT, free_port, start_hub, stop_hub  # noqa: E402

PASSWORD = "p@ss\"w\\ord<&'>"
HUB_NAME = "Wizard & \"Test\" <Hub>"
POWERSHELL = shutil.which("powershell") or shutil.which("pwsh")
PS_SCRIPT = ROOT / "windows" / "Setup.ps1"
SH_SCRIPT = ROOT / "linux" / "setup.sh"


def find_bash() -> str | None:
    """A real bash for setup.sh. On Windows prefer Git's bash over the WSL launcher."""
    if os.name == "nt":
        for base in (os.environ.get("ProgramFiles"), os.environ.get("ProgramFiles(x86)")):
            if base and (Path(base) / "Git" / "bin" / "bash.exe").is_file():
                return str(Path(base) / "Git" / "bin" / "bash.exe")
        return None
    return shutil.which("bash")


BASH = find_bash()


def posix(path: Path) -> str:
    """Path text as the Git bash wizard sees it."""
    text = path.as_posix()
    if os.name == "nt" and len(text) > 2 and text[1] == ":":
        return "/" + text[0].lower() + text[2:]
    return text


def answers_text(values: dict[str, str]) -> str:
    return "".join(f"{key}={value}\n" for key, value in values.items())


def base_answers(work: Path, port: int, posix_paths: bool) -> dict[str, str]:
    path = posix if posix_paths else (lambda p: str(p))
    return {
        "program_dir": path(BIN),
        "config_dir": path(work / "config"),
        "script_dir": path(work / "Scripts"),
        "cert_dir": path(work / "certs"),
        "log_file": path(work / "hub.log"),
        "hub_name": HUB_NAME,
        "hub_description": "Made by the wizard",
        "owner": "iceman",
        "port": str(port),
        "ipv4_enabled": "1",
        "ipv6_enabled": "1",
        "bind_address4": "127.0.0.1",
        "bind_address6": "::1",
        "hub_address4": "127.0.0.1",
        "hub_address6": "::1",
        "tls_enabled": "1",
        "tls_generate": "1",
        "tls_common_name": "localhost",
        "plugin_hbri": "1",
        "hbri_token_lifetime": "30",
        "motd": "Welcome\\nto the wizard hub",
        "admin_nick": "WizardAdmin",
        "admin_level": "10",
        "ip_lookup": "0",
        "open_firewall": "0",
        "install_service": "0",
    }


def full_answers(work: Path, port: int, posix_paths: bool) -> dict[str, str]:
    """Every key answered, so nothing is asked or defaulted."""
    values = base_answers(work, port, posix_paths)
    values.update({
        "relative": "", "website": "", "network": "", "topic": "", "tls_min_version": "2",
        "plugin_script": "1", "plugin_bloom": "1", "plugin_rtf0": "1", "plugin_bbs0": "1",
        "hbri_address4": "127.0.0.1", "hbri_address6": "::1",
        "script_bans": "1", "script_guard": "1", "script_op": "1", "script_bot": "1",
        "script_history": "1", "script_texts": "1", "script_community": "1",
        "max_users": "-1", "allow_reg": "1", "allow_nick_change": "1", "op_level": "3",
        "min_chat_level": "0", "min_main_chat_level": "0", "min_download_level": "0", "min_search_level": "0",
        "announce_cfg": "1", "pass_in_list": "0", "send_version": "1",
        "bot_name": "Bot", "bot_description": "", "bot_email": "",
        "history_max": "500", "history_default": "50", "history_connect": "10",
        "bbs0_board_name": "general", "bbs0_board_title": "General discussion",
        "bbs0_board_description": "Anything about this hub", "bbs0_board_subscribe": "guest", "bbs0_board_post": "registered",
        "bbs0_max_posts": "5000", "bbs0_post_interval": "60", "bbs0_max_subscriptions": "8", "bbs0_compact_every": "256",
        "advanced": "0", "log_enabled": "1", "rules": "", "about": "", "admin_create": "1",
    })
    del values["relative"]
    return values


def run_wizard(kind: str, answers: Path, cwd: Path, extra: list[str] | None = None, env: dict[str, str] | None = None):
    # MSYS_NO_PATHCONV keeps Git bash from rewriting openssl's "/CN=..." subject as a Windows path.
    environment = dict(os.environ, ADCHPP_ADMIN_PASSWORD=PASSWORD, MSYS_NO_PATHCONV="1")
    environment.update(env or {})
    if kind == "ps":
        command = [POWERSHELL, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(PS_SCRIPT),
                   "-Answers", str(answers), "-NonInteractive"] + (extra or [])
    else:
        command = [BASH, str(SH_SCRIPT), "--answers", str(answers), "--non-interactive"] + (extra or [])
    return subprocess.run(command, cwd=cwd, env=environment, capture_output=True, text=True, timeout=240)


def must_succeed(result: subprocess.CompletedProcess[str]) -> str:
    assert result.returncode == 0, (result.stdout, result.stderr)
    return result.stdout


# ----- structure comparison -------------------------------------------------

PATH_ATTRIBUTES = {"Path", "scriptPath", "Certificate", "PrivateKey", "TrustedPath", "DHParams"}


def normalized(element: ET.Element):
    attributes = {k: ("<path>" if k in PATH_ATTRIBUTES else v) for k, v in element.attrib.items()}
    text = (element.text or "").strip()
    if element.tag == "LogFile":
        text = "<path>"
    return (element.tag, tuple(sorted(attributes.items())), text, tuple(normalized(child) for child in element))


def snapshot(config: Path) -> dict[str, object]:
    result: dict[str, object] = {}
    for path in sorted(config.iterdir()):
        if path.suffix == ".xml":
            result[path.name] = normalized(ET.parse(path).getroot())
        elif path.name == "settings.txt":
            result[path.name] = json.loads(path.read_text(encoding="utf-8"))
        elif path.name == "users.txt":
            data = json.loads(path.read_text(encoding="utf-8"))
            for account in data:
                account.pop("regtime")
            result[path.name] = data
        elif path.suffix == ".txt":
            result[path.name] = path.read_text(encoding="utf-8").splitlines()
    return result


# ----- hub login ------------------------------------------------------------

class Session:
    def __init__(self, port: int, host: str, family: int, tls: bool):
        raw = socket.socket(family, socket.SOCK_STREAM)
        raw.settimeout(5)
        if tls:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
            context.check_hostname = False
            context.verify_mode = ssl.CERT_NONE
            self.socket = context.wrap_socket(raw, server_hostname="localhost")
        else:
            self.socket = raw
        self.socket.connect((host, port, 0, 0) if family == socket.AF_INET6 else (host, port))
        self.buffer = b""

    def send(self, line: str) -> None:
        self.socket.sendall((line + "\n").encode())

    def read(self) -> str:
        while b"\n" not in self.buffer:
            block = self.socket.recv(65536)
            assert block, "hub closed the connection"
            self.buffer += block
        raw, self.buffer = self.buffer.split(b"\n", 1)
        return raw.decode()

    def until(self, prefix: str, limit: int = 120) -> str:
        seen = []
        for _ in range(limit):
            line = self.read()
            seen.append(line)
            if line.startswith(prefix):
                return line
        raise AssertionError((prefix, seen))

    def close(self) -> None:
        self.socket.close()


def login(port: int, host: str, family: int, work: Path, nick: str, password: str):
    """Returns (supports, hub INF line, whether the login completed)."""
    session = Session(port, host, family, tls=True)
    try:
        session.send("HSUP ADBASE ADTIGR ADHBRI")
        supports = set(session.until("ISUP ").split()[1:])
        sid = session.until("ISID ").split()[1]
        hub_inf = ""
        pid = b"W" * 24
        secondary = "6" if family == socket.AF_INET else "4"
        session.send(f"BINF {sid} NI{nick} PD{base64.b32encode(pid).decode().rstrip('=')} "
                     f"ID{tiger(pid, work)} SL4 FS0 I40.0.0.0 I6:: U{secondary}12345")
        challenge = session.until("IGPA ").split()[1]
        salt = base64.b32decode(challenge + "=" * (-len(challenge) % 8))
        session.send("HPAS " + tiger(password.encode() + salt, work))
        for _ in range(60):
            line = session.read()
            if line.startswith("IINF "):
                hub_inf = line
            if line.startswith("ISTA 2") or line.startswith("ISTA 1"):
                return supports, hub_inf, False
            assert not line.startswith("ITCP "), "HBRI challenge sent before login completed"
            if line.startswith("BINF " + sid + " "):
                assert not field(line, "I" + secondary) and not field(line, "U" + secondary), line
                callback_host, callback_family = (("::1", socket.AF_INET6) if secondary == "6"
                                                  else ("127.0.0.1", socket.AF_INET))
                request = session.until("ITCP ")
                assert field(request, "I" + secondary) == callback_host
                assert field(request, "P" + secondary) == str(port)
                validation = Session(port, callback_host, callback_family, tls=True)
                try:
                    validation.send("HTCP TO" + field(request, "TO"))
                    assert validation.until("ISTA ").startswith("ISTA 000 ")
                finally:
                    validation.close()
                update = session.until("BINF " + sid + " ")
                assert field(update, "I" + secondary) == callback_host, update
                assert field(update, "U" + secondary) == "12345", update
                return supports, hub_inf, True
        return supports, hub_inf, False
    finally:
        session.close()


def field(line: str, name: str) -> str:
    # A broadcast SID can coincidentally start with a field name such as I6.
    first = 2 if line.startswith("BINF ") else 1
    for part in line.split()[first:]:
        if part.startswith(name):
            return part[2:].replace(r"\s", " ").replace(r"\n", "\n").replace("\\\\", "\\")
    return ""


# ----- tests ----------------------------------------------------------------

def hub_runs_on_generated_config(kind: str) -> None:
    with tempfile.TemporaryDirectory(prefix="adchpp-wizard-") as temporary:
        work = Path(temporary)
        shutil.copytree(ROOT / "plugins" / "Script" / "examples", work / "Scripts")
        port = free_port()
        values = base_answers(work, port, posix_paths=(kind == "sh"))
        answers = work / "answers.conf"
        answers.write_text(answers_text(values), encoding="utf-8")
        output = must_succeed(run_wizard(kind, answers, work))
        assert "Administrator 'WizardAdmin' saved" in output, output

        config = work / "config"
        for name in ("adchpp.xml", "Script.xml", "HBRI.xml", "RTF0.xml", "BBS0.xml", "settings.txt", "users.txt", "motd.txt"):
            assert (config / name).is_file(), name
        assert (config / "motd.txt").read_text().splitlines() == ["Welcome", "to the wizard hub"]
        for name in ("cacert.pem", "privkey.pem", "dhparam.pem"):
            assert (work / "certs" / name).is_file(), name

        env = dict(os.environ, LUA_PATH=f"{(work / 'Scripts').as_posix()}/?.lua;{BIN.as_posix()}/lua/?.lua;;")
        process = start_hub(config, port, env)
        try:
            if kind == "sh" and sys.platform.startswith("linux"):
                original_key = (work / "certs/privkey.pem").read_bytes()
                blocked = run_wizard(kind, answers, work, extra=["--force"])
                assert blocked.returncode and "cannot lock configuration" in blocked.stderr, blocked
                assert (work / "certs/privkey.pem").read_bytes() == original_key
                assert not list(config.glob("backup-*"))
            supports, hub_inf, ok = login(port, "127.0.0.1", socket.AF_INET, work, "WizardAdmin", PASSWORD)
            assert ok, "the generated administrator could not log in over IPv4"
            assert {"ADHBRI", "ADRTF0", "ADBBS0"} <= supports, supports
            assert field(hub_inf, "NI") == HUB_NAME, hub_inf
            assert field(hub_inf, "DE") == "Made by the wizard", hub_inf
            _, _, ok6 = login(port, "::1", socket.AF_INET6, work, "WizardAdmin", PASSWORD)
            assert ok6, "the generated administrator could not log in over IPv6"
            _, _, bad = login(port, "127.0.0.1", socket.AF_INET, work, "WizardAdmin", PASSWORD + "x")
            assert not bad, "a wrong password was accepted"
        finally:
            stop_hub(process)
        if kind == "sh" and os.name == "posix":
            assert process.returncode == 0, "SIGTERM did not complete normal shutdown"
            for name in ("users.txt", "users.txt.tmp"):
                account_file = config / name
                assert account_file.stat().st_mode & 0o077 == 0, name
                assert json.loads(account_file.read_text())[0]["nick"] == "WizardAdmin"
        log = (work / "hub.log").read_text(encoding="utf-8", errors="replace")
        assert "HBRI enabled" in log, log
        assert "Validation token lifetime is 30 seconds" in log, log
        for problem in ("HBRI disabled", "Settings loading", "Users not loaded", "Unable to load"):
            assert problem not in log, (problem, log)


def both_wizards_agree() -> None:
    snapshots = {}
    for kind in ("ps", "sh"):
        with tempfile.TemporaryDirectory(prefix="adchpp-wizard-") as temporary:
            work = Path(temporary)
            values = full_answers(work, 2790, posix_paths=(kind == "sh"))
            values.update({"advanced": "1", "overflow_timeout": "45000", "bbs0_board_name": "chat-1",
                           "bbs0_board_title": "Chat & more", "tls_min_version": "3", "max_users": "50",
                           "bot_name": "Helper", "script_guard": "0", "script_community": "0",
                           "website": "https://example.org/?a=1&b=2", "plugin_bloom": "0"})
            answers = work / "answers.conf"
            answers.write_text(answers_text(values), encoding="utf-8")
            must_succeed(run_wizard(kind, answers, work))
            snapshots[kind] = snapshot(work / "config")
    assert snapshots["ps"] == snapshots["sh"], {
        name: (snapshots["ps"].get(name), snapshots["sh"].get(name))
        for name in set(snapshots["ps"]) | set(snapshots["sh"]) if snapshots["ps"].get(name) != snapshots["sh"].get(name)
    }
    scripts = [child[2] for child in snapshots["ps"]["Script.xml"][3][0][3]]
    assert scripts == ["access.lua", "access.bans.lua", "access.op.lua", "access.bot.lua",
                       "history.lua", "texts.lua"], scripts


IP_CASES = {
    "dual-stack with a NAT-ed public IPv4": (
        "4 eth0 192.168.1.5\n6 eth0 2001:db8::5\n6 eth0 2001:db8::99 temporary\n6 eth0 fe80::1\n4 lo 127.0.0.1",
        {"ip_lookup": "1"},
        {"ADCHPP_SETUP_PUBLIC_IP4": "203.0.113.7", "ADCHPP_SETUP_PUBLIC_IP6": "2001:db8::5"},
        ["sits behind NAT", "HBRI is recommended", "HubAddress4=203.0.113.7 HubAddress6=2001:db8::5",
         "temporary (privacy) IPv6 addresses were ignored", "Public IPv4: 203.0.113.7"],
    ),
    "IPv4 only": (
        "4 eth0 192.168.1.5\n6 eth0 fe80::1",
        {},
        {},
        ["only one usable address family", "will not be enabled"],
    ),
    "private IPv4 with unique-local IPv6": (
        "4 eth0 10.0.0.9\n6 eth0 fd12:3456::9",
        {},
        {},
        ["not both publicly reachable", "HubAddress4=10.0.0.9 HubAddress6=fd12:3456::9"],
    ),
    "no address at all": ("4 lo 127.0.0.1", {}, {}, ["no usable address was found"]),
}


def ip_helper_verdicts(kind: str) -> None:
    for title, (addresses, answers, env, expected) in IP_CASES.items():
        with tempfile.TemporaryDirectory(prefix="adchpp-wizard-") as temporary:
            work = Path(temporary)
            answer_file = work / "answers.conf"
            answer_file.write_text(answers_text(answers), encoding="utf-8")
            flag = ["-IpHelper"] if kind == "ps" else ["--ip-helper"]
            result = run_wizard(kind, answer_file, work, flag, dict(env, ADCHPP_SETUP_TEST_ADDRS=addresses))
            output = must_succeed(result)
            for text in expected:
                assert text in output, (kind, title, text, output)
            assert set(work.iterdir()) == {answer_file}, "the IP helper must not write files"


def rejects_bad_answers(kind: str) -> None:
    cases = [
        ({"bogus_key": "1"}, "unknown answer key"),
        ({"port": "70000"}, "port"),
        ({"ipv6_enabled": "0"}, "HBRI needs IPv4 and IPv6"),
        ({"bind_address4": "999.1.1.1"}, "bind_address4"),
        ({"hub_address6": "2001:::1"}, "hub_address6"),
        ({"bbs0_board_subscribe": "everyone"}, "bbs0_board_subscribe"),
        ({"admin_nick": "bad nick"}, "admin_nick"),
        ({"advanced": "1", "buffer_size": "1000", "max_buffer_size": "500"}, "max_buffer_size"),
    ]
    for override, expected in cases:
        with tempfile.TemporaryDirectory(prefix="adchpp-wizard-") as temporary:
            work = Path(temporary)
            values = base_answers(work, free_port(), posix_paths=(kind == "sh"))
            values.update(override)
            answers = work / "answers.conf"
            text = answers_text(values)
            answers.write_text(text, encoding="utf-8")
            result = run_wizard(kind, answers, work)
            assert result.returncode != 0, (kind, override, result.stdout)
            assert expected in result.stdout + result.stderr, (kind, override, result.stdout, result.stderr)
            assert not (work / "config").exists(), (kind, override, "nothing may be written when an answer is bad")
    with tempfile.TemporaryDirectory(prefix="adchpp-wizard-") as temporary:
        work = Path(temporary)
        values = base_answers(work, free_port(), posix_paths=(kind == "sh"))
        answers = work / "answers.conf"
        answers.write_text(answers_text(values), encoding="utf-8")
        result = subprocess.run(
            [POWERSHELL, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(PS_SCRIPT), "-Answers", str(answers), "-NonInteractive"]
            if kind == "ps" else [BASH, str(SH_SCRIPT), "--answers", str(answers), "--non-interactive"],
            cwd=work, env={k: v for k, v in os.environ.items() if k != "ADCHPP_ADMIN_PASSWORD"},
            capture_output=True, text=True, timeout=120)
        assert result.returncode != 0 and "ADCHPP_ADMIN_PASSWORD" in result.stdout + result.stderr, result
        assert not (work / "config").exists()


def rerun_makes_backups(kind: str) -> None:
    with tempfile.TemporaryDirectory(prefix="adchpp-wizard-") as temporary:
        work = Path(temporary)
        values = base_answers(work, free_port(), posix_paths=(kind == "sh"))
        answers = work / "answers.conf"
        answers.write_text(answers_text(values), encoding="utf-8")
        must_succeed(run_wizard(kind, answers, work))
        first = (work / "config" / "adchpp.xml").read_text()
        values["hub_name"] = "Second name"
        answers.write_text(answers_text(values), encoding="utf-8")
        must_succeed(run_wizard(kind, answers, work))
        assert "Second name" in (work / "config" / "adchpp.xml").read_text()
        backups = list((work / "config").glob("backup-*"))
        assert len(backups) == 1, backups
        assert (backups[0] / "adchpp.xml").read_text() == first
        # The existing account list must survive a second run (no --force).
        accounts = json.loads((work / "config" / "users.txt").read_text())
        assert [a["nick"] for a in accounts] == ["WizardAdmin"], accounts


def interactive_prompts(kind: str) -> None:
    """Unanswered questions are asked: Enter takes the default, bad input asks again."""
    with tempfile.TemporaryDirectory(prefix="adchpp-wizard-") as temporary:
        work = Path(temporary)
        values = full_answers(work, free_port(), posix_paths=(kind == "sh"))
        for key in ("hub_name", "hub_description", "website", "network", "topic", "bbs0_post_interval"):
            del values[key]
        values["overflow_limit"] = "40"  # limits can be set without being asked (advanced=0)
        answers = work / "answers.conf"
        answers.write_text(answers_text(values), encoding="utf-8")
        # Question order: hub_name, hub_description, website, network, topic ... bbs0_post_interval ... confirmation.
        typed = ["Interactive Hub", "Typed description", "https://example.org", "", "", "abc", "-5", "45", "y"]
        if kind == "ps":
            command = [POWERSHELL, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(PS_SCRIPT), "-Answers", str(answers)]
        else:
            command = [BASH, str(SH_SCRIPT), "--answers", str(answers)]
        env = dict(os.environ, ADCHPP_ADMIN_PASSWORD=PASSWORD, ADCHPP_SETUP_FORCE_INTERACTIVE="1", MSYS_NO_PATHCONV="1")
        result = subprocess.run(command, cwd=work, env=env, input="\n".join(typed) + "\n" + "\n" * 40,
                                capture_output=True, text=True, timeout=240)
        assert result.returncode == 0, (kind, result.stdout, result.stderr)
        assert "enter a whole number from 0 to 86400" in result.stdout + result.stderr, (result.stdout, result.stderr)
        config = work / "config"
        adchpp = ET.parse(config / "adchpp.xml").getroot()
        assert adchpp.find("Settings/HubName").text == "Interactive Hub"
        assert adchpp.find("Settings/Description").text == "Typed description"
        assert adchpp.find("Settings/OverflowLimit").text == "40"
        assert adchpp.find("Settings/OverflowTimeout").text == "60000"
        assert ET.parse(config / "BBS0.xml").getroot().find("Settings").get("PostInterval") == "45"
        assert json.loads((config / "settings.txt").read_text())["website"] == "https://example.org"


def linux_service_unit() -> None:
    with tempfile.TemporaryDirectory(prefix="adchpp service ") as temp:
        work = Path(temp)
        program = work / "Hub 50% $test"
        program.mkdir()
        (program / "adchppd").symlink_to(BIN / "adchppd")
        values = base_answers(work, free_port(), True)
        values.update(program_dir=str(program), install_service="1", admin_create="0",
                      tls_enabled="0", tls_generate="0")
        answers = work / "answers.conf"
        answers.write_text(answers_text(values))
        must_succeed(run_wizard("sh", answers, work))
        unit = program / "adchpp.service"
        content = unit.read_text()
        assert "UMask=0077\n" in content and "User=" in content
        assert "User=root\n" not in content and "User=0\n" not in content
        assert f'WorkingDirectory={work}/Hub 50%% $test\n' in content
        assert f'ExecStart="{work}/Hub 50%% $test/adchppd" -c "{work}/config"' in content
        if shutil.which("systemd-analyze"):
            subprocess.run(["systemd-analyze", "verify", "--man=no", unit], check=True, timeout=20)
        # A piped writer runs in a subshell. Propagate its error to setup.sh.
        (work / "config" / "users.txt").mkdir()
        values["admin_create"] = "1"
        answers.write_text(answers_text(values))
        failed = run_wizard("sh", answers, work, extra=["--force"])
        assert failed.returncode and "expected a regular file" in failed.stderr, failed
        assert "Administrator 'WizardAdmin' saved" not in failed.stdout


def main() -> None:
    native = "ps" if os.name == "nt" else "sh"
    kinds = [kind for kind, tool in (("ps", POWERSHELL), ("sh", BASH)) if tool]
    assert native in kinds, "the native setup script cannot run here"
    if (BIN / ("adchppd.exe" if os.name == "nt" else "adchppd")).is_file():
        hub_runs_on_generated_config(native)
        print(f"hub starts and the administrator logs in on {native} output")
        if sys.platform.startswith("linux"):
            linux_service_unit()
            print("Linux service file permissions and path quoting passed")
    else:
        print(f"no hub binary in {BIN}: skipping the hub start")
    if len(kinds) == 2:
        both_wizards_agree()
        print("Setup.ps1 and setup.sh write the same configuration")
    for kind in kinds:
        ip_helper_verdicts(kind)
        rejects_bad_answers(kind)
        rerun_makes_backups(kind)
        interactive_prompts(kind)
        print(f"{kind}: IP helper, validation, backups and prompts ok")
    print("Setup wizard tests passed")


if __name__ == "__main__":
    main()
