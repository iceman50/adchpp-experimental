"""Embed the shipped XML templates and option help without executing any Lua."""
import json
from pathlib import Path
import re
import sys


def catalog(files):
    result = {"xml": {}, "lua": {}}
    # Settings in the bundled scripts are top-level tables. Inner functions
    # and aliases are indented. Dynamic defaults must stay owned by Lua.
    declarations = re.compile(
        r"^(?:(?P<group>(?:fl_|li_|en_)?settings)\.(?P<key>\w+)\s*="
        r"|access\.add_setting\('(?P<extra>\w+)',)\s*\{(.*?)^\}", re.M | re.S)
    for path in files:
        text = path.read_text(encoding="utf-8-sig")
        if path.suffix == ".xml":
            result["xml"][path.name] = text
            continue
        for match in declarations.finditer(text):
            group = (match["group"] or "settings") + ".txt"
            name = match["key"] or match["extra"]
            body = match[4]
            help_text = re.search(r'^\s*help\s*=\s*"(.*)"', body, re.M)
            default = re.search(r'^\s*value\s*=\s*([^\n]+)', body, re.M)
            if not default:
                raise ValueError(f"Check {path.name} option {name}")
            value = default[1].strip().rstrip(",")
            item = {"help": help_text[1] if help_text else name, "default": value,
                    "numeric": bool(re.match(r"-?\d|access\.settings\.oplevel", value))}
            result["lua"].setdefault(group, {})[name] = item
    return result


if __name__ == "__main__":
    data = catalog(map(Path, sys.argv[1:-1]))
    Path(sys.argv[-1]).write_text('R"catalog(' + json.dumps(data) + ')catalog"\n', encoding="ascii")
