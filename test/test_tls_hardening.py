#!/usr/bin/env python3
# Copyright (C) 2026 iceman50
# Licensed under GPL-3.0-or-later.

"""End-to-end tests of the TLS settings of an ADCH++ listener.

Starts the real adchppd with a secure listener and connects to it with `openssl s_client`:

* TLS 1.3 uses the post-quantum hybrid X25519MLKEM768 when the client offers it, and a classical group otherwise;
* TLS 1.2 only agrees keys with forward secrecy by default (no static RSA, no non-ephemeral CBC suites), and
  CipherSuites1_2 / Groups change that;
* DHParams is optional;
* invalid CipherSuites1_2 or Groups values make the listener fail with a log line instead of starting weakly;
* the log gets a summary of the negotiated protocols and groups when the hub stops.

Usage: test_tls_hardening.py [path-to-bin]   (needs `openssl` 3.5 or later on PATH; otherwise it is skipped)
"""

from __future__ import annotations

import html
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_BIN = ROOT / "build" / "experimental" / "release-mingw-x64" / "bin"
BIN = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else DEFAULT_BIN
HUB = BIN / ("adchppd.exe" if os.name == "nt" else "adchppd")
OPENSSL = shutil.which("openssl")


def openssl_version() -> tuple[int, int]:
    output = subprocess.run([OPENSSL, "version"], capture_output=True, text=True, check=True).stdout
    match = re.search(r"OpenSSL (\d+)\.(\d+)", output)
    return (int(match.group(1)), int(match.group(2))) if match else (0, 0)


def free_port() -> int:
    probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
    probe.close()
    return port


def generate_certificate(directory: Path) -> tuple[Path, Path, Path]:
    key, cert, trusted = directory / "privkey.pem", directory / "cacert.pem", directory / "trusted"
    trusted.mkdir()
    subprocess.run(
        [OPENSSL, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", str(key), "-out", str(cert),
         "-days", "2", "-subj", "/CN=localhost"],
        check=True, capture_output=True,
    )
    return cert, key, trusted


def write_config(directory: Path, port: int, tls_files, extra: str = "") -> None:
    cert, key, trusted = (html.escape(str(path), quote=True) for path in tls_files)
    log_path = html.escape(str(directory / "adchpp.log"), quote=True)
    (directory / "adchpp.xml").write_text(
        """<?xml version="1.0" encoding="utf-8"?>
<ADCHubPlusPlus>
  <Settings><Log type="int">1</Log><LogFile type="string">{log}</LogFile></Settings>
  <Servers>
    <Server Port="{port}" BindAddress4="127.0.0.1" TLS="1" Certificate="{cert}" PrivateKey="{key}" TrustedPath="{trusted}" {extra}/>
  </Servers>
  <Plugins Path="{plugins}"></Plugins>
</ADCHubPlusPlus>
""".format(log=log_path, port=port, cert=cert, key=key, trusted=trusted, extra=extra,
           plugins=html.escape(str(BIN) + os.sep, quote=True)),
        encoding="utf-8",
    )


class Hub:
    """A running adchppd; stopped like a user does it, with ctrl-c, so that it logs its shutdown summary."""

    def __init__(self, directory: Path, port: int, expect_listener: bool = True) -> None:
        self.directory = directory
        self.port = port
        self.stopped_cleanly = False
        flags = subprocess.CREATE_NEW_CONSOLE if os.name == "nt" else 0
        self.process = subprocess.Popen(
            [str(HUB), "-c", str(directory)], cwd=str(BIN), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, creationflags=flags,
        )
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                if not expect_listener and self.process.returncode != 0:
                    break
                raise AssertionError("hub exited during startup:\n" + self.process.stdout.read())
            if self.log_text().find("Listening on") >= 0 or self.log_text().find("Unable to bind listener") >= 0:
                break
            time.sleep(0.05)
        self.listening = self._can_connect()
        if expect_listener and not self.listening:
            raise AssertionError("hub is not listening:\n" + self.log_text())

    def _can_connect(self) -> bool:
        try:
            socket.create_connection(("127.0.0.1", self.port), timeout=0.3).close()
            return True
        except OSError:
            return False

    def log_text(self) -> str:
        log = self.directory / "adchpp.log"
        return log.read_text(encoding="utf-8", errors="replace") if log.exists() else ""

    def stop(self) -> bool:
        """Ask for a normal shutdown; True if the hub shut down by itself."""
        if self.process.poll() is None:
            if os.name == "nt":
                # Attach to the hub's own console and send it ctrl-c without hurting this process.
                helper = (
                    "import ctypes,sys\n"
                    "k=ctypes.windll.kernel32\n"
                    "k.FreeConsole()\n"
                    "ok=k.AttachConsole(int(sys.argv[1]))\n"
                    "k.SetConsoleCtrlHandler(None,True)\n"
                    "k.GenerateConsoleCtrlEvent(0,0)\n"
                    "k.FreeConsole()\n"
                )
                subprocess.run([sys.executable, "-c", helper, str(self.process.pid)], timeout=10)
            else:
                self.process.send_signal(2)
        try:
            self.process.wait(timeout=10)
            self.stopped_cleanly = True
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait(timeout=5)
            self.stopped_cleanly = False
        return self.stopped_cleanly


def s_client(port: int, *args: str) -> tuple[bool, str]:
    """Connects with openssl s_client; returns whether the handshake succeeded, and its output."""
    command = [OPENSSL, "s_client", "-connect", "127.0.0.1:%d" % port, "-brief"] + list(args)
    result = subprocess.run(command, input="", capture_output=True, text=True, timeout=15)
    output = result.stdout + result.stderr
    return ("Protocol version" in output or "Protocol  :" in output) and "handshake failure" not in output \
        and "no shared cipher" not in output and "alert" not in output.lower(), output


def group_of(output: str) -> str:
    match = (re.search(r"Negotiated TLS1\.3 group: (\S+)", output) or re.search(r"Peer Temp Key: ([^,\s]+)", output)
             or re.search(r"Server Temp Key: ([^,\s]+)", output))
    return match.group(1) if match else ""


class Failure(Exception):
    pass


def check(condition: bool, message: str, detail: str = "") -> None:
    if not condition:
        raise Failure(message + ("\n" + detail if detail else ""))


def with_hub(tls_files, extra: str, body, expect_listener: bool = True) -> Hub:
    directory = Path(tempfile.mkdtemp(prefix="adchpp-tls-"))
    port = free_port()
    write_config(directory, port, tls_files, extra)
    hub = Hub(directory, port, expect_listener)
    try:
        body(hub)
    finally:
        hub.stop()
    return hub


def main() -> int:
    if not HUB.exists():
        print("TLS hardening tests skipped: %s was not found" % HUB)
        return 0
    if not OPENSSL or openssl_version() < (3, 5):
        print("TLS hardening tests skipped: openssl 3.5 or later is needed on PATH")
        return 0

    work = Path(tempfile.mkdtemp(prefix="adchpp-tls-cert-"))
    tls_files = generate_certificate(work)
    passed = 0

    def default_listener(hub: Hub) -> None:
        # TLS 1.3 with a client that offers the hybrid: the hybrid is used.
        ok, out = s_client(hub.port, "-tls1_3")
        check(ok, "TLS 1.3 handshake failed", out)
        check(group_of(out) == "X25519MLKEM768", "expected X25519MLKEM768, got %r" % group_of(out), out)

        # A classical-only client still connects.
        ok, out = s_client(hub.port, "-tls1_3", "-groups", "X25519")
        check(ok and group_of(out).lower() == "x25519", "classical TLS 1.3 client: got %r" % group_of(out), out)

        # TLS 1.2 with forward secrecy works.
        ok, out = s_client(hub.port, "-tls1_2", "-cipher", "ECDHE-RSA-AES128-GCM-SHA256")
        check(ok, "TLS 1.2 ECDHE-RSA-AES128-GCM-SHA256 was refused", out)
        ok, out = s_client(hub.port, "-tls1_2", "-cipher", "ECDHE-RSA-AES128-SHA256")
        check(ok, "the CBC suite older clients need was refused", out)

        # TLS 1.2 without forward secrecy does not.
        for suite in ("AES128-GCM-SHA256", "AES256-GCM-SHA384", "AES256-SHA", "AES128-SHA"):
            ok, out = s_client(hub.port, "-tls1_2", "-cipher", suite)
            check(not ok, "static-RSA suite %s was accepted" % suite, out)

    def run(name: str, tls_files, extra: str, body, expect_listener: bool = True) -> None:
        nonlocal passed
        try:
            hub = with_hub(tls_files, extra, body, expect_listener)
        except Failure as failure:
            print("FAIL %s: %s" % (name, failure))
            raise
        passed += 1
        print("ok   " + name)
        return hub

    try:
        hub = run("default settings, no DHParams", tls_files, 'MinVersion="2" SecurityLevel="1"', default_listener)

        # The hub's log gets a summary of what was negotiated when it stops (and once an hour while it runs). A
        # console that ignores ctrl-c, such as some test harnesses, can't stop it that way; then this is skipped.
        if hub.stopped_cleanly:
            summary = [line for line in hub.log_text().splitlines() if "TLS handshakes since the last summary" in line]
            check(len(summary) == 1, "expected one TLS summary in the log after stopping", hub.log_text())
            check("TLSv1.3 X25519MLKEM768 (post-quantum)" in summary[0], "summary lacks the hybrid: " + summary[0])
            check("TLSv1.3 x25519" in summary[0], "summary lacks the classical TLS 1.3 group: " + summary[0])
            check("TLSv1.2 x25519" in summary[0], "summary lacks TLS 1.2: " + summary[0])
            check("used the post-quantum key exchange" in summary[0], "summary lacks the totals: " + summary[0])
            passed += 1
            print("ok   shutdown summary: " + summary[0].split("summary: ", 1)[1])
        else:
            print("note the hub could not be stopped with ctrl-c here, so the shutdown summary was not checked")

        def old_ciphers(hub: Hub) -> None:
            ok, out = s_client(hub.port, "-tls1_2", "-cipher", "AES128-GCM-SHA256")
            check(ok, "CipherSuites1_2=\"DEFAULT\" should allow OpenSSL's own list", out)

        run("CipherSuites1_2=DEFAULT restores OpenSSL's list", tls_files, 'CipherSuites1_2="DEFAULT"', old_ciphers)

        def only_one_suite(hub: Hub) -> None:
            ok, out = s_client(hub.port, "-tls1_2", "-cipher", "ECDHE-RSA-AES128-GCM-SHA256")
            check(not ok, "a suite outside CipherSuites1_2 was accepted", out)
            ok, out = s_client(hub.port, "-tls1_2", "-cipher", "ECDHE-RSA-AES256-GCM-SHA384")
            check(ok, "the suite in CipherSuites1_2 was refused", out)

        run("CipherSuites1_2 sets the list", tls_files, 'CipherSuites1_2="ECDHE-RSA-AES256-GCM-SHA384"', only_one_suite)

        def classical_groups(hub: Hub) -> None:
            ok, out = s_client(hub.port, "-tls1_3")
            check(ok and group_of(out).lower() == "x25519", "Groups=X25519 should negotiate X25519, got %r" % group_of(out), out)

        run("Groups sets the key exchange groups", tls_files, 'Groups="X25519"', classical_groups)

        def library_groups(hub: Hub) -> None:
            ok, out = s_client(hub.port, "-tls1_3")
            check(ok and group_of(out) == "X25519MLKEM768", "Groups=DEFAULT: OpenSSL 3.5 defaults to the hybrid", out)

        run("Groups=DEFAULT leaves OpenSSL's groups", tls_files, 'Groups="DEFAULT"', library_groups)

        def tls13_only(hub: Hub) -> None:
            ok, out = s_client(hub.port, "-tls1_2")
            check(not ok, "MinVersion=3 accepted TLS 1.2", out)
            ok, out = s_client(hub.port, "-tls1_3")
            check(ok and group_of(out) == "X25519MLKEM768", "MinVersion=3 with the hybrid", out)

        run("MinVersion=3 requires TLS 1.3", tls_files, 'MinVersion="3"', tls13_only)

        # DHParams given as before still works.
        dh = Path(work) / "dhparam.pem"
        subprocess.run([OPENSSL, "dhparam", "-out", str(dh), "2048"], check=True, capture_output=True)

        def with_dh(hub: Hub) -> None:
            ok, out = s_client(hub.port, "-tls1_3")
            check(ok and group_of(out) == "X25519MLKEM768", "a listener with DHParams", out)

        run("DHParams given as before", tls_files, 'DHParams="%s"' % html.escape(str(dh), quote=True), with_dh)

        def no_listener(hub: Hub) -> None:
            check(not hub.listening, "a listener with an invalid value started")
            check("Unable to bind listener" in hub.log_text(), "the log doesn't say why", hub.log_text())
            check(hub.process.wait(timeout=3) != 0, "startup failure returned success")

        run("an invalid Groups value stops the listener", tls_files, 'Groups="NOTAGROUP"', no_listener, False)
        run("an invalid CipherSuites1_2 value stops the listener", tls_files, 'CipherSuites1_2="NOSUCHCIPHER"', no_listener, False)
    except Failure as failure:
        print(failure)
        return 1
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print("%d TLS hardening checks passed" % passed)
    return 0


if __name__ == "__main__":
    sys.exit(main())
