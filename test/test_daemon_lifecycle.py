#!/usr/bin/env python3
"""Exercise daemon startup, idle login expiry and Unix signal handling on loopback."""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET

from test_hbri_plugin import BIN, HUB, free_port, generate_tls_files, write_config


def configure(folder: Path, port: int, tls_files=None) -> Path:
    write_config(folder, port, False, ipv6_listener=False, tls_files=tls_files)
    path = folder / "adchpp.xml"
    tree = ET.parse(path)
    tree.find("Plugins").clear()
    ET.SubElement(tree.find("Settings"), "LogTimeout", type="int").text = "500"
    tree.write(path, encoding="utf-8")
    return path


def failed_start(folder: Path, message: str) -> None:
    result = subprocess.run([HUB, "-c", folder], cwd=BIN, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, timeout=5)
    assert result.returncode != 0 and message in result.stdout, (result.returncode, result.stdout)


def startup_checks(folder: Path) -> None:
    with socket.socket() as occupied:
        occupied.bind(("127.0.0.1", free_port()))
        occupied.listen()
        config = configure(folder, occupied.getsockname()[1])
        failed_start(folder, "No listeners started")
        tree = ET.parse(config)
        tree.find("Servers/Server").set("BindAddress6", "::1")
        tree.write(config)
        failed_start(folder, "One or more configured listeners failed")
    configure(folder, free_port())
    for field, value in (("TLS", "true"), ("TLS", "10"), ("Port", "65536"), ("Port", "0")):
        tree = ET.parse(config)
        tree.find("Servers/Server").set(field, value)
        tree.write(config)
        failed_start(folder, field)
        configure(folder, free_port())
    config.write_text("<ADCHubPlusPlus><Servers/></ADCHubPlusPlus>")
    failed_start(folder, "No listeners started")


def detached_start(folder: Path) -> None:
    pid_file = folder / "detached.pid"
    args = [HUB, "-d", "-c", folder, "-p", pid_file.name]
    # The parent must report failure if the detached child rejects its config.
    (folder / "adchpp.xml").write_text("<ADCHubPlusPlus><Servers/></ADCHubPlusPlus>")
    result = subprocess.run(args, cwd=BIN, capture_output=True, timeout=6)
    assert result.returncode != 0 and not pid_file.exists(), result
    port = free_port()
    configure(folder, port)
    result = subprocess.run(args, cwd=BIN, capture_output=True, timeout=6)
    assert result.returncode == 0, result
    pid = int(pid_file.read_text())
    assert pid > 1
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=3) as client:
            client.sendall(b"HSUP ADBASE ADTIGR\n")
            assert b"ISUP " in client.recv(4096)
    finally:
        os.kill(pid, signal.SIGTERM)
        deadline = time.monotonic() + 4
        while pid_file.exists() and time.monotonic() < deadline:
            time.sleep(0.03)
        assert not pid_file.exists()


def plugin_checks(folder: Path) -> None:
    config = configure(folder, free_port())
    tree = ET.parse(config)
    plugins = tree.find("Plugins")
    plugins.set("Path", str(BIN) + os.sep)
    plugin = ET.SubElement(plugins, "Plugin")
    plugin.text = "MissingPolicy"
    tree.write(config)
    failed_start(folder, "Failed to initialize configured plugins")
    plugin.text = "Script"
    tree.write(config)
    failed_start(folder, "Failed to initialize configured plugins")

    scripts = folder / "Scripts"
    script = ET.Element("ScriptPlugin")
    engine = ET.SubElement(script, "Engine", language="lua", scriptPath=str(scripts) + os.sep)
    ET.SubElement(engine, "Script").text = "access.lua"
    ET.ElementTree(script).write(folder / "Script.xml")
    failed_start(folder, "Failed to initialize configured plugins")
    shutil.copytree(Path(__file__).resolve().parents[1] / "plugins/Script/examples", scripts)
    # The shipped sample omits Plugins/@Path. Loading access.lua must still
    # resolve the native bindings beside the executable, even after chdir.
    plugins.attrib.pop("Path")
    tree.write(config)
    account = '{"nick":"Member","level":1,"password":"test-only"}'
    for contents in ("invalid JSON", "{}", "[{}]", '[{"nick":"Member","level":1}]',
                     f"[{account},{account}]"):
        (folder / "users.txt").write_text(contents)
        failed_start(folder, "Failed to initialize configured plugins")
    assert "Cannot load users.txt" in (folder / "adchpp.log").read_text()
    # Only a valid backup may recover an otherwise unusable primary.
    backup = f"[{account}]"
    (folder / "users.txt.tmp").write_text(backup)
    process = subprocess.Popen([HUB, "-c", folder], cwd=BIN, stdout=subprocess.DEVNULL)
    try:
        with connected(int(tree.find("Servers/Server").get("Port")), process) as client:
            client.sendall(b"HSUP ADBASE ADTIGR\n")
            assert b"ISUP " in client.recv(4096)
        assert (folder / "users.txt").read_text() == backup
    finally:
        if process.poll() is None:
            process.terminate()
        process.wait(timeout=5)


def connected(port: int, process: subprocess.Popen) -> socket.socket:
    deadline = time.monotonic() + 6
    while process.poll() is None and time.monotonic() < deadline:
        try:
            return socket.create_connection(("127.0.0.1", port), timeout=3)
        except ConnectionRefusedError:
            time.sleep(0.03)
    raise AssertionError("loopback listener did not start")


def idle_login(folder: Path, tls_files=None) -> None:
    port = free_port()
    configure(folder, port, tls_files)
    pid_file = folder / "audit.pid"
    args = [HUB, "-c", folder]
    if os.name == "posix":
        args.extend(["-p", pid_file.name])
    process = subprocess.Popen(args, cwd=BIN, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        with connected(port, process) as client:
            if sys.platform.startswith("linux"):
                failed_start(folder, "Cannot lock configuration directory")
            if not tls_files:
                client.sendall(b"HSUP ADBASE ADTIGR\n")
                response = b""
                while b"IINF " not in response:
                    block = client.recv(4096)
                    assert block, "hub closed during greeting"
                    response += block
            # Leave plain ADC login or TLS handshake pending with no other connections.
            start = time.monotonic()
            try:
                while client.recv(4096):
                    pass
            except ConnectionResetError:
                pass
            elapsed = time.monotonic() - start
            assert 0.15 < elapsed < 2.5, elapsed
        assert process.poll() is None
        if os.name == "posix":
            assert int(pid_file.read_text()) == process.pid
            process.send_signal(signal.SIGINT if tls_files else signal.SIGTERM)
            assert process.wait(timeout=4) == 0
            assert not pid_file.exists()
            assert "Shutting down" in (folder / "adchpp.log").read_text()
    finally:
        if process.poll() is None:
            process.kill()
            process.wait(timeout=5)


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="adchpp-lifecycle-") as temp:
        folder = Path(temp)
        startup_checks(folder)
        if os.name == "posix":
            detached_start(folder)
        plugin_checks(folder)
        idle_login(folder)
        tls_files = generate_tls_files(folder)
        if tls_files:
            idle_login(folder, tls_files)
            for field, value in (("MinVersion", "256"), ("SecurityLevel", "abc"), ("SecurityLevel", "6")):
                config = configure(folder, free_port(), tls_files)
                tree = ET.parse(config)
                tree.find("Servers/Server").set(field, value)
                tree.write(config)
                failed_start(folder, field)
    print("Daemon startup, idle deadlines and shutdown tests passed")


if __name__ == "__main__":
    main()
