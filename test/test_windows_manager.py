#!/usr/bin/env python3
# Copyright (C) 2026 iceman50. GPL-3.0-or-later.
"""Drive the native LibDWT controls against an isolated copy of a Windows build."""

from contextlib import ExitStack, contextmanager
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import xml.etree.ElementTree as ET

if sys.platform != "win32":
    import unittest
    raise unittest.SkipTest("Windows manager only")

from test_community import Client
from test_extension_plugins import BIN, ROOT, free_port

user = c.WinDLL("user32", use_last_error=True)
callback = c.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
send = user.SendMessageW
send.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
send.restype = c.c_ssize_t
user.GetPropW.argtypes = [w.HWND, w.LPCWSTR]
user.GetPropW.restype = w.HANDLE


def native_dark_available():
    class HighContrast(c.Structure):
        _fields_ = [("size", w.UINT), ("flags", w.DWORD), ("scheme", w.LPWSTR)]

    settings = HighContrast(c.sizeof(HighContrast))
    assert user.SystemParametersInfoW(0x42, settings.size, c.byref(settings), 0)  # SPI_GETHIGHCONTRAST
    return sys.getwindowsversion().build >= 18362 and not settings.flags & 1


def children(parent):
    found = []

    @callback
    def visit(hwnd, _):
        found.append(hwnd)
        return True

    user.EnumChildWindows(parent, visit, 0)
    return found


def text(hwnd):
    buf = c.create_unicode_buffer(send(hwnd, 14, 0, 0) + 1)
    send(hwnd, 13, len(buf), c.addressof(buf))
    return buf.value


def set_text(hwnd, string):
    buf = c.create_unicode_buffer(string)
    if "textbox" in kind(hwnd):
        # Native multiline edits omit EN_CHANGE on WM_SETTEXT.
        send(hwnd, 0xb1, 0, -1)
        send(hwnd, 0xc2, 1, c.addressof(buf))
    else:
        assert send(hwnd, 12, 0, c.addressof(buf))


def kind(hwnd):
    buf = c.create_unicode_buffer(256)
    user.GetClassNameW(hwnd, buf, 256)
    return buf.value.lower()


def wait(check, description):
    end = time.monotonic() + 8
    while time.monotonic() < end:
        found = check()
        if found:
            return found
        time.sleep(.04)
    raise AssertionError(description)


class UI:
    def __init__(self, proc):
        self.proc = proc
        self.window = wait(self.find, "manager startup")
        wait(lambda: self.control("Save setup", optional=True), "initial setup")

    def windows(self):
        found = []

        @callback
        def visit(hwnd, _):
            pid = w.DWORD()
            user.GetWindowThreadProcessId(hwnd, c.byref(pid))
            if pid.value == self.proc.pid:
                found.append(hwnd)
            return True

        user.EnumWindows(visit, 0)
        return found

    def find(self):
        assert self.proc.poll() is None, self.proc.returncode
        for hwnd in self.windows():
            if kind(hwnd) == "#32770":
                raise AssertionError([text(h) for h in children(hwnd)])
            if text(hwnd) == "ADCH++ Manager":
                return hwnd

    def controls(self, cls=None):
        def shown(hwnd):
            while hwnd and hwnd != self.window:
                if not user.GetWindowLongW(hwnd, -16) & 0x10000000:
                    return False
                hwnd = user.GetParent(hwnd)
            return hwnd == self.window

        return [h for h in children(self.window) if shown(h) and (not cls or cls in kind(h))]

    def control(self, caption, optional=False):
        for h in self.controls():
            if text(h) == caption:
                return h
        if not optional:
            raise AssertionError(f"Missing control {caption}")

    def invoke(self, hwnd, msg, wp=0, lp=0, dialog=None):
        worker = threading.Thread(target=send, args=(hwnd, msg, wp, lp), daemon=True)
        worker.start()
        end = time.monotonic() + 5
        while worker.is_alive():
            assert time.monotonic() < end, "UI did not respond"
            for h in self.windows():
                if kind(h) == "#32770":
                    if not user.IsWindowVisible(h):
                        continue
                    message = " ".join(text(i) for i in children(h))
                    # Windows can assign either IDOK or IDCANCEL to a lone OK.
                    button = user.GetDlgItem(h, 6) or next(i for i in children(h) if kind(i) == "button")
                    assert dialog and dialog in message, (dialog, message)
                    send(button, 0xf5, 0, 0)
                    wait(lambda: not user.IsWindow(h), "closing dialog")
                    dialog = None
                    worker.join(.5)
            worker.join(.01)
        assert not dialog, f"Missing prompt for {dialog}"

    def click(self, caption, dialog=None):
        self.invoke(self.control(caption), 0xf5, dialog=dialog)  # BM_CLICK

    def theme(self):
        sidebar = user.GetParent(self.control("Theme"))
        return next(h for h in self.controls("combobox") if user.GetParent(h) == sidebar)

    def page_combos(self):
        theme = self.theme()
        return [h for h in self.controls("combobox") if h != theme]

    def select(self, index, combo=False, dialog=None, theme=False):
        child = self.theme() if theme else self.page_combos()[0] if combo else self.controls("listbox")[0]
        combo = combo or theme
        # CB_SETCURSEL or LB_SETCURSEL, then notify the DWT parent.
        assert send(child, 0x14e if combo else 0x186, index, 0) == index
        code = 9 if combo else 1  # CBN_SELENDOK or LBN_SELCHANGE
        self.invoke(user.GetParent(child), 0x111, code << 16 | user.GetDlgCtrlID(child), child, dialog)

    def edits(self):
        return self.controls("textbox")[1:]  # skip the read-only folder path


def exercise(ui, config, program):
    assert not config.exists()
    port = free_port()
    fields = ui.edits()
    assert len(fields) == 9
    name = "Test & <Hub> \u2603"
    set_text(fields[0], name)
    theme = ui.theme()
    assert send(theme, 0x146, 0, 0) == 3  # CB_GETCOUNT
    for index, caption in [(2, "Light Mode"), (0, "Native Dark Mode"), (1, "Dark Mode")]:
        ui.select(index, theme=True)
        assert text(theme) == caption
        # Catch an outdated application manifest silently forcing both dark
        # choices to use DWT's fallback rendering on recent Windows builds.
        native = user.GetPropW(ui.control("Save setup"), "dwt.Appearance.NativeTheme")
        assert bool(native) == (index == 0 and native_dark_available()), caption
        assert text(ui.edits()[0]) == name and not config.exists()
        assert ui.control("Unsaved changes on this page.")
    print("Live theme changes preserved unsaved setup fields", flush=True)
    set_text(fields[1], "65536")
    set_text(fields[5], "Operator")
    set_text(fields[7], "test-password")
    set_text(fields[8], "test-password")
    ui.click("Save setup", "Port must be")
    assert not config.exists()
    set_text(fields[1], str(port))
    ui.click("Save setup")
    core = config / "adchpp.xml"
    assert ET.parse(core).findtext("Settings/HubName") == name
    assert ET.parse(core).find("Servers/Server").get("BindAddress4") == "127.0.0.1"
    for plugin in ("HBRI", "Script", "BBS0", "RTF0"):
        ET.parse(config / (plugin + ".xml"))
    print("Setup, validation and UTF-8 XML passed", flush=True)

    # The Lua name overrides the XML. Holding the second file open prevents
    # ReplaceFileW from installing it after the XML replacement has succeeded.
    settings = config / "settings.txt"
    settings.write_text('{"name":"Old override","passinlist":0}')
    original = core.read_bytes()
    ui.click("Hub settings")
    assert text(ui.edits()[0]) == "Old override"
    set_text(ui.edits()[0], "Revised hub")
    with settings.open("rb"):
        ui.click("Save changes", "Cannot replace settings.txt")
    assert core.read_bytes() == original
    assert json.loads(settings.read_bytes())["name"] == "Old override"
    assert not list(config.glob("*.previous"))
    ui.click("Save changes")
    assert json.loads(settings.read_bytes())["name"] == ET.parse(core).findtext("Settings/HubName") == "Revised hub"
    print("Coordinated XML and Lua saves and rollback on a locked file passed", flush=True)

    ui.click("MOTD and files")
    set_text(ui.edits()[0], "Welcome, friends!\r\nSecond line \u2603")
    ui.click("Save changes")
    assert (config / "motd.txt").read_text(encoding="utf-8") == "Welcome, friends!\nSecond line \u2603"
    ui.click("Accounts")
    users = config / "users.txt"
    assert text(ui.edits()[0]) == "Operator"
    assert not text(ui.edits()[3])
    set_text(ui.edits()[1], "7")
    set_text(ui.edits()[5], '{"regby":"owner","future":{"kept":true}}')
    ui.click("Save changes")
    first = json.loads(users.read_bytes())[0]
    assert first["level"] == 7 and first["password"] == "test-password" and first["future"]["kept"]
    ui.select(1)
    fields = ui.edits()
    set_text(fields[0], "Operator")
    for i in [3, 4]:
        set_text(fields[i], 'test-\\password"')
    ui.click("Save changes", "same nickname")
    set_text(fields[0], "Guest2")
    ui.click("Save changes")
    assert json.loads(users.read_bytes())[1]["nick"] == "Guest2"
    ui.click("Delete account...", "Delete the account")
    assert json.loads(users.read_bytes()) == [first]
    print("MOTD and account creation, editing and deletion passed", flush=True)

    ui.click("Lua settings")
    ui.select(1, combo=True)
    set_text(ui.edits()[0], "5")
    ui.click("Save changes")
    assert list(json.loads((config / "fl_settings.txt").read_bytes()).values()) == [5]
    ui.click("Plugin XML")
    ui.select(1)  # HBRI
    ui.select(4, combo=True)  # TokenLifetime
    set_text(ui.edits()[0], "27")
    ui.click("Save changes")
    hbri = config / "HBRI.xml"
    assert ET.parse(hbri).find("Settings").get("TokenLifetime") == "27"

    # An explicit callback overrides a newer listener address. Check that
    # the helper can restore inheritance without overwriting other settings.
    original = core.read_bytes()
    listener = ET.parse(core)
    listener.find("Servers/Server").attrib.update(BindAddress6="::1", HubAddress6="::1")
    listener.write(core, encoding="utf-8")
    ui.click("Reload from disk")
    set_text(ui.edits()[1], f'<HBRI><Settings Enabled="0" Port="{port}" Address6="2001:db8::abcd" TokenLifetime="27"/></HBRI>')
    ui.click("Refresh fields")
    assert any("HBRI.xml Address6" in text(h) and "Check this address" in text(h) for h in ui.controls())
    preferred = ui.page_combos()[1]
    if send(preferred, 0x146, 0, 0) > 1:  # CB_GETCOUNT, local IPv6 is optional
        suggested = text(preferred)
        ui.click("Set Address6")
        assert ET.fromstring(text(ui.edits()[1])).find("Settings").get("Address6") == suggested
        assert any("matches a preferred IPv6" in text(h) for h in ui.controls())
    assert send(preferred, 0x14e, 0, 0) == 0  # inherit HubAddress6
    ui.click("Set Address6")
    assert any("adchpp.xml HubAddress6" in text(h) and "::1" in text(h) for h in ui.controls())
    assert ET.parse(hbri).find("Settings").get("Port") != str(port)
    ui.click("Save changes")
    saved = ET.parse(hbri).find("Settings")
    assert not saved.get("Address6") and saved.get("TokenLifetime") == "27"
    assert saved.get("Enabled") == "0" and saved.get("Port") == str(port)
    core.write_bytes(original)
    print("HBRI stale address detection, preferred address selection and listener inheritance passed", flush=True)
    custom = config / "ZCustom.xml"
    custom.write_text('<Custom><!--note--><Rule Mode="A"/><Rule Mode="B"/></Custom>')
    ui.click("Reload from disk")
    ui.select(4)
    assert not ui.control("Set Address6", optional=True)
    ui.select(1, combo=True)
    assert text(ui.edits()[0]) == "B"
    set_text(ui.edits()[0], "B & C")
    ui.click("Save changes")
    assert "<!--note-->" in custom.read_text()
    assert [r.get("Mode") for r in ET.parse(custom).findall("Rule")] == ["A", "B & C"]
    saved = custom.read_bytes()
    set_text(ui.edits()[1], "<Broken>")
    ui.click("Save changes", "Invalid XML")
    assert custom.read_bytes() == saved
    ui.click("Reload from disk", "Discard")
    set_text(ui.edits()[1], "<Custom/>")
    custom.write_text("<ExternallyUpdated/>")
    ui.click("Save changes", "changed on disk")
    assert custom.read_text() == "<ExternallyUpdated/>"
    ui.click("Reload from disk", "Discard")
    print("Lua and plugin settings passed", flush=True)

    ui.click("Plugins")
    ui.click("Move down")
    ui.click("Save changes")
    assert ET.parse(core).findtext("Plugins/Plugin") == "Bloom"
    ui.click("Listeners and TLS")
    ui.select(1)
    ui.click("Use local IPs")
    addresses = ui.page_combos()
    assert any(text(h) for h in addresses)
    for h, ip in zip(addresses, ["", "::1", "", "::1"]):
        set_text(h, ip)
    fields = ui.edits()
    set_text(fields[0], str(free_port()))
    ui.click("Enable TLS")
    ui.click("Save changes", "requires both")
    set_text(fields[2], "tls.crt")
    set_text(fields[3], "tls.key")
    set_text(fields[-1], "DEFAULT")
    ui.click("Save changes")
    entry = ET.parse(core).findall("Servers/Server")[1]
    assert entry.get("BindAddress6") == "::1" and entry.get("TLS") == "1" and entry.get("Groups") == "DEFAULT"
    ui.click("Remove listener", "Remove this listener")
    assert len(ET.parse(core).findall("Servers/Server")) == 1
    print("Plugin load order, IP helper, IPv6 and TLS listener edits passed", flush=True)

    ui.click("Live console")
    console = ui.edits()[0]
    log = config / "logs" / time.strftime("adchpp%Y%m.log")
    log.parent.mkdir()
    log.write_bytes(b"existing log\r\n")
    wait(lambda: "existing log" in text(console), "configured log path")
    with log.open("ab") as stream:
        stream.write(b"new entry\r\n")
    wait(lambda: "new entry" in text(console), "live log append")
    log.write_bytes(b"rotated\r\n")
    wait(lambda: "rotated" in text(console), "log truncation")
    ui.click("Hub settings")
    ui.click("Write the hub log")
    ui.click("Save changes")
    assert ET.parse(core).findtext("Settings/Log") == "0"
    ui.click("Live console")
    ui.click("Start hub")
    console = ui.edits()[0]
    wait(lambda: "Script.dll loaded" in text(console), "live hub output")
    assert any("Running here" in text(h) and "PID" in text(h) for h in ui.controls())
    ui.select(0, theme=True)
    assert text(ui.theme()) == "Native Dark Mode" and "Script.dll loaded" in text(console)
    assert not user.IsWindowEnabled(ui.control("Start hub"))
    assert user.IsWindowEnabled(ui.control("Stop hub"))
    assert log.read_bytes() == b"rotated\r\n"
    duplicate = subprocess.run([program / "adchppd.exe", "-c", config], capture_output=True, timeout=4)
    assert duplicate.returncode and b"already in use" in duplicate.stderr
    with ExitStack() as stack:
        client = Client(stack, port, program, "Operator", True)
        assert any("Welcome, friends!" in line for line in client.login)
    ui.click("Stop hub", "Disconnect clients")
    wait(lambda: "Hub stopped (exit code 0)" in text(console), "clean managed shutdown")
    assert "Shutting down" in text(console)
    print("Live console, configuration lock, administrator login, MOTD and clean shutdown passed", flush=True)


@contextmanager
def manager(program, config=None):
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = subprocess.SW_HIDE
    args = [program / "adchpp-manager.exe"]
    if config:
        args.extend(["-c", config])
    env = dict(os.environ, LOCALAPPDATA=str(program.parent / "user prefs"))
    with subprocess.Popen(args, cwd=program, startupinfo=startup, env=env) as proc:
        try:
            ui = UI(proc)
            yield ui
            user.PostMessageW(ui.window, 0x10, 0, 0)
            assert proc.wait(5) == 0
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(5)


@contextmanager
def external_hub(program, config=None):
    # Start the daemon independently, with no manager control pipe.
    args = [program / "adchppd.exe"]
    if config:
        args.extend(["-c", config])
    folder = config or program / "config"
    folder.mkdir(exist_ok=True)
    log = folder / f"test-{time.time_ns()}.log"
    (folder / "adchpp.xml").write_text(
        f'<ADCHubPlusPlus><Settings><Log type="int">1</Log><LogFile type="string">{log.name}</LogFile>'
        f'</Settings><Servers><Server Port="{free_port()}" BindAddress4="127.0.0.1"/></Servers></ADCHubPlusPlus>')
    with subprocess.Popen(args, cwd=program, creationflags=subprocess.CREATE_NO_WINDOW,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as proc:
        try:
            wait(lambda: log.exists() and "Listening on" in log.read_text(errors="replace"),
                 "external hub startup")
            yield proc
            assert proc.poll() is None, "Closing the manager stopped the external hub"
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait(5)


def external_detection(work, program):
    with external_hub(program) as proc:
        with manager(program) as ui:
            assert text(ui.theme()) == "Native Dark Mode"
            ui.select(2, theme=True)
            assert text(ui.theme()) == "Light Mode"
            assert any("Running externally" in text(h) and f"PID {proc.pid}" in text(h) for h in ui.controls())
            assert not user.IsWindowEnabled(ui.control("Save setup"))
            ui.click("Live console")
            assert not user.IsWindowEnabled(ui.control("Start hub"))
            assert not user.IsWindowEnabled(ui.control("Stop hub"))
            wait(lambda: "Listening on" in text(ui.edits()[0]), "external log")

    other = work / "other installation"
    other.mkdir()
    for name in ("adchppd.exe", "adchpp.dll"):
        shutil.copy2(program / name, other)
    with external_hub(other), manager(program) as ui:
        assert text(ui.theme()) == "Light Mode"
        print("Theme choice persisted across restarts and configuration folders", flush=True)
        assert ui.control("Hub stopped")
        assert user.IsWindowEnabled(ui.control("Save setup"))
        with external_hub(program, work / "second config") as second:
            wait(lambda: any("Other configuration active" in text(h) for h in ui.controls()), "alternate config")
            assert any(f"PID {second.pid}" in text(h) for h in ui.controls())
            assert user.IsWindowEnabled(ui.control("Save setup"))
            with external_hub(program) as proc:
                wait(lambda: any(f"PID {proc.pid}" in text(h) for h in ui.controls()), "external hub on setup page")
                assert not user.IsWindowEnabled(ui.control("Save setup"))
                ui.click("Live console")
                assert not user.IsWindowEnabled(ui.control("Start hub"))
            wait(lambda: user.IsWindowEnabled(ui.control("Start hub")), "selected hub exit")
            assert any(f"PID {second.pid}" in text(h) for h in ui.controls())
        wait(lambda: user.IsWindowEnabled(ui.control("Start hub")), "external hub exit")
        wait(lambda: ui.control("Hub stopped", optional=True), "all sibling hubs stopped")
        assert not user.IsWindowEnabled(ui.control("Stop hub"))
    print("External discovery, PID, separate installations and configs, log and stop detection passed", flush=True)


def run(work):
    program = work / "program"
    config = work / "hub config"
    program.mkdir()
    for name in ["adchpp-manager.exe", "adchppd.exe", "adchpp.dll", "alua.dll", "luadchpp.dll",
                 "luadchppbloom.dll", "lfs.dll", "Bloom.dll", "Script.dll", "BBS0.dll", "RTF0.dll", "HBRI.dll"]:
        shutil.copy2(BIN / name, program)
    for folder in ["lua", "mime", "socket"]:
        shutil.copytree(BIN / folder, program / folder)
    scripts = BIN / "Scripts" if (BIN / "Scripts").is_dir() else ROOT / "plugins/Script/examples"
    shutil.copytree(scripts, program / "Scripts")
    (program / "Scripts/FL_DataBase").mkdir(exist_ok=True)
    with manager(program, config) as ui:
        exercise(ui, config, program)
    external_detection(work, program)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="adchpp-manager-") as tmp:
        run(Path(tmp))
