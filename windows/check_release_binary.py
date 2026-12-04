"""Check each native file before NSIS embeds it in the experimental x64 installer."""

from pathlib import Path
import re
import subprocess
import sys


def check(binary):
    try:
        report = subprocess.check_output(
            ["objdump", "-f", "-p", str(binary)],
            text=True, errors="replace",
        )
    except FileNotFoundError:
        sys.exit("Add the MinGW-w64 bin directory containing objdump to PATH.")

    if "file format pei-x86-64" not in report:
        sys.exit(f"{binary} is not an x64 binary.")
    imports = re.findall(r"^\s*dll name:\s*(\S+)", report.lower(), re.MULTILINE)
    if not imports:
        sys.exit(f"Could not read the DLL dependencies of {binary}.")
    external_runtimes = ("libgcc", "libstdc++", "libwinpthread", "msvcp", "vcruntime", "libssl", "libcrypto")
    for name in imports:
        if "boost" in name or name.startswith(external_runtimes):
            sys.exit(f"{binary} imports {name}. Rebuild the MinGW-w64 release with static OpenSSL.")
    if binary.name.lower() == "adchpp.dll":
        for symbol in ("__cxa_throw", "_Unwind_Resume"):
            if not re.search(r"\]\s+" + symbol + r"$", report, re.MULTILINE):
                sys.exit(f"{binary} must export {symbol} for its C++ plugins.")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
