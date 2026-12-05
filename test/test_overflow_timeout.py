#!/usr/bin/env python3
# Copyright (C) 2026 iceman50
# Licensed under GPL-3.0-or-later.

"""A client that stops reading must be dropped once OverflowTimeout passes.

Before the fix, ManagedSocket::write restarted the overflow timer on every
write that exceeded MaxBufferSize, so a stalled client was never disconnected
while the hub kept broadcasting to it and its queue grew without limit.
"""

from __future__ import annotations

import html
import os
from pathlib import Path
import socket
import sys
import tempfile
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_hbri_plugin import ADCConnection, BIN, free_port, start_hub, stop_hub  # noqa: E402

OVERFLOW_TIMEOUT_MS = 1000
LINE = "BMSG %s " + "x" * 3000 + "\n"


def write_config(directory: Path, port: int) -> None:
    log_path = html.escape(str(directory / "adchpp.log"), quote=True)
    plugin_path = html.escape(str(BIN) + os.sep, quote=True)
    (directory / "adchpp.xml").write_text(
        """<?xml version="1.0" encoding="utf-8"?>
<ADCHubPlusPlus>
  <Settings>
    <Log type="int">1</Log><LogFile type="string">{log}</LogFile>
    <BufferSize type="int">1024</BufferSize>
    <MaxBufferSize type="int">8192</MaxBufferSize>
    <OverflowTimeout type="int">{timeout}</OverflowTimeout>
    <OverflowLimit type="int">100</OverflowLimit>
  </Settings>
  <Servers><Server Port="{port}" BindAddress4="127.0.0.1"/></Servers>
  <Plugins Path="{plugins}"/>
</ADCHubPlusPlus>
""".format(log=log_path, port=port, plugins=plugin_path, timeout=OVERFLOW_TIMEOUT_MS),
        encoding="utf-8",
    )


def stalled_client(port: int) -> socket.socket:
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2048)
    sock.settimeout(3)
    sock.connect(("127.0.0.1", port))
    sock.sendall(b"HSUP ADBASE ADTIGR\n")
    seen = b""
    while b"IINF " not in seen:
        seen += sock.recv(4096)
    sid = [l for l in seen.decode().split("\n") if l.startswith("ISID ")][0].split()[1]
    sock.sendall(("BINF %s NIstalled\n" % sid).encode())
    return sock


def run(directory: Path) -> None:
    port = free_port()
    write_config(directory, port)
    process = start_hub(directory, port)
    stop = threading.Event()
    try:
        stalled = stalled_client(port)
        time.sleep(0.3)  # let the login finish; from here on this client never reads

        sender = ADCConnection("127.0.0.1", port, socket.AF_INET)
        sid, _ = sender.handshake("flooder")
        sender.until(lambda line: line.startswith("BINF " + sid + " "))
        sender.socket.settimeout(0.2)

        def drain() -> None:
            while not stop.is_set():
                try:
                    if not sender.socket.recv(1 << 20):
                        return
                except socket.timeout:
                    continue
                except OSError:
                    return

        reader = threading.Thread(target=drain, daemon=True)
        reader.start()

        # Keep the hub broadcasting to the stalled client for well over the timeout.
        payload = (LINE % sid).encode()
        deadline = time.monotonic() + 6
        while time.monotonic() < deadline:
            sender.socket.sendall(payload)
            time.sleep(0.002)
        stop.set()
        reader.join(timeout=2)

        # The hub must have dropped the stalled client: reading it now ends in EOF
        # or a reset instead of the connection staying open.
        stalled.settimeout(3)
        closed = False
        end = time.monotonic() + 15
        while time.monotonic() < end:
            try:
                if not stalled.recv(1 << 20):
                    closed = True
                    break
            except socket.timeout:
                break
            except OSError:
                closed = True
                break
        assert closed, "the stalled client was not disconnected after OverflowTimeout"
        stalled.close()
        sender.close()
    finally:
        stop.set()
        stop_hub(process)


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="adchpp-overflow-test-") as temporary:
        run(Path(temporary))
    print("Overflow timeout test passed")


if __name__ == "__main__":
    main()
