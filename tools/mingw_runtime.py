"""Expose one copy of the MinGW C++ and unwind runtimes through adchpp.dll."""

from pathlib import Path
import subprocess


def compiler_output(env, option):
    return subprocess.check_output([env.subst("$CXX"), option], env=env["ENV"], text=True).strip()


def archive(env, *names):
    for name in names:
        path = Path(compiler_output(env, "-print-file-name=" + name))
        if path.is_file():
            return str(path.resolve())
    raise RuntimeError("The MinGW toolchain is missing " + " or ".join(names))


def write_exports(target, source, env):
    nm = compiler_output(env, "-print-prog-name=nm")

    def symbols(node):
        listing = subprocess.check_output(
            [nm, "-g", "-P", "--defined-only", node.abspath], env=env["ENV"], text=True
        )
        for line in listing.splitlines():
            fields = line.split()
            if len(fields) >= 3 and len(fields[1]) == 1:
                yield fields[0], fields[1]

    # Import archives identify the public functions and data. Some historical
    # DLL exports only exist in shared builds of GCC and cannot be re-exported.
    imports = set()
    functions = set()
    for library in source[:2]:
        for name, kind in symbols(library):
            if name.startswith("__imp_"):
                imports.add(name[6:])
            elif kind == "T":
                functions.add(name)
    static = {name for library in source[2:] for name, kind in symbols(library)}
    exported = imports & static
    if not {"__cxa_throw", "_Unwind_Resume"} <= exported:
        raise RuntimeError("Cannot find the public MinGW exception runtime in the selected archives")
    entries = [name if name in functions else name + " DATA" for name in sorted(exported)]
    Path(target[0].abspath).write_text("EXPORTS\n" + "\n".join(entries) + "\n", encoding="ascii")

    # The compiler adds -lstdc++ and -lgcc_s itself. Redirect both searches to
    # the core import library, including references introduced late in the link.
    for link_script in target[1:]:
        Path(link_script.abspath).write_text("INPUT ( -ladchpp )\n", encoding="ascii")


def prepare(env, directory):
    archives = []
    if not (env.GetOption("clean") or env.GetOption("help")):
        archives = [
            archive(env, "libstdc++.dll.a"), archive(env, "libgcc_s.dll.a", "libgcc_s.a"),
            archive(env, "libstdc++.a"), archive(env, "libgcc.a"), archive(env, "libgcc_eh.a"),
        ]
    names = ["runtime.def", "libstdc++.dll.a", "libgcc_s.a"]
    files = env.Command([directory.File(name) for name in names], archives, write_exports)
    env.Depends(files, env.File("#tools/mingw_runtime.py"))
    return files[0]
