# ADCH++ Experimental

ADCH++ is a hub server for the [ADC protocol](https://adc.sourceforge.io/ADC.html)
used by Direct Connect file-sharing networks. The core is small and
extensible through plugins, and the bundled Lua scripting plugin implements
most of the hub's user-facing features (registration, access levels, commands,
and so on).

**ADCH++ Experimental** is a fork that modernizes the code base and hardens the
hub. Everything built from it is experimental: use a separate test
configuration and do not point it at an existing production installation
without a backup.

## What is different from upstream

- **C++17 and standalone Asio.** The vendored Boost tree and the Boost runtime
  libraries are gone; the hub and plugins build against standalone
  [Asio](https://github.com/chriskohlhoff/asio/releases/tag/asio-1-30-2)
  (reference version 1.30.2).
- **Plugin API version 2.** Native plugins must be rebuilt together with the
  hub.
- **Windows builds use MinGW-w64.** The hub, plugins, and Lua bindings share
  the C++ GNU and exception runtimes inside `adchpp.dll`, so no standalone
  libstdc++/libgcc DLLs are needed. Use the complete experimental binary set
  when migrating an existing installation; third-party native plugins need the
  matching toolchain and import library.
- **Hardened TLS.** Forward-secret cipher suites only by default, explicit
  TLS 1.3 key exchange groups including the post-quantum hybrid
  X25519MLKEM768, and an hourly handshake summary in the log.
- **Hardened login and protocol handling.** Command size limits are enforced
  before buffering, CIDs and password hashes are strictly validated and
  compared in constant time, password challenges come from a secure random
  source, and the registered level is applied only after the password is
  verified.
- **Extension plugins.** RTF0 (rich text), BBS0 (bulletin board), and HBRI
  (hybrid IPv4/IPv6 reachability validation), alongside the Bloom filter and
  Script plugins.
- **Community features** in the Lua scripts: member help, maintenance notices,
  and private reports.
- **Windows manager.** The optional native LibDWT manager
  handles first setup, listeners, plugin XML, Lua policy, accounts, hub texts
  and a live console. The [standalone PyQt6 editor](adchpp-ui/README.md)
  remains available for cross-platform offline configuration.

The full list of changes is in [changelog-iceman50.txt](changelog-iceman50.txt).
The upstream project history remains in [changelog.txt](changelog.txt).

## Building

Requirements: Python 3, [SCons](https://scons.org) 4.0 or newer, SWIG, a C++17
compiler, OpenSSL development files, and the standalone Asio headers.

```sh
scons mode=release
```

If `asio.hpp` is not on your compiler's include path, pass
`asio_include=/path/to/asio/include`. Build products are written under
`build/experimental/`.

For the optional Windows manager, add `tools=mingw arch=x64 manager=yes`
to the SCons command. Set `libdwt` to the LibDWT source tree with its matching
MinGW-w64 library and `json_include` to the directory containing
`nlohmann/json.hpp`. Run `makensis /DWITH_MANAGER ADCHPP.nsi` to include
the manager in the Windows installer.

To package a Linux x86-64 release build with Lua and the bundled plugins, run
`bash linux/package.sh` from the source directory. The archive and its SHA-256
checksum are written to `build/experimental/`. Extract the archive in a new
folder, run `./setup.sh` there and follow the [first-time setup](#first-time-setup) instructions.

To run directly from a new Linux build directory, copy the bundled scripts
and run the wizard as the account that will run the hub. The wizard creates
the configuration and first administrator.

```sh
cd build/experimental/release-default-x64/bin/
mkdir -p Scripts
cp ../../../../plugins/Script/examples/*.lua Scripts/
bash ../../../../linux/setup.sh
./adchppd -c "$PWD/config"
```

## First-time setup

On Windows, launch `adchpp-manager.exe` from a manager-enabled package.
Pick a writable configuration folder, complete **Initial setup**, then open
**Live console** to start the hub. To edit an existing hub, stop it and open
the folder containing its `adchpp.xml`.

`Setup.cmd` (in the program folder of a Windows install, `windows/Setup.cmd` in
the source tree) and `bash linux/setup.sh` ask for hub, network, TLS, plugin and
policy option, write the configuration files, and create the first
administrator. They include an IP helper that analyzes your IPv4 and IPv6
addresses and says whether HBRI makes sense for your network. For unattended
setup, supply a file with one `key=value` answer per line. The scripts list
the supported names in `$Keys` and `KEYS`, respectively.

On Linux, run setup as the hub user. Stop the hub before running setup again.
With the default configuration directory, start the hub from the program folder
with `./adchppd -c "$PWD/config"`. Use Ctrl+C to stop it.

The upstream ADCH++ releases are available from
[SourceForge](https://sourceforge.net/projects/adchpp); the experimental
version is built from this repository.

## Documentation

- [First-time setup](#first-time-setup) covers the manager and setup wizards.
- [Basic guide](docs/user_guide/basic_guide.txt) ([online](https://adchpp.sourceforge.io/user_guide/basic_guide.html)):
  setup for beginners, including platform notes, dependencies, and hub setup.
- [Expert guide](docs/user_guide/expert_guide.txt) ([online](https://adchpp.sourceforge.io/user_guide/expert_guide.html)):
  scripting, compiling, and contributing.

Release packages also ship these under `docs/`. The guides are AsciiDoc files.

## Tests

The `test/` directory holds Python and C++ tests that start the hub and
exercise it end to end (community features, TLS hardening, HBRI and the
extension plugins, Lua reload, and more). The TLS test needs OpenSSL 3.5 or
newer on `PATH`.

## License

ADCH++ is licensed under the GPL; see [LICENSE](LICENSE) and
[License.txt](License.txt). Plugins you write must be released under a
GPL-compatible license. Third-party components are listed in
[ThirdPartyLicenses.txt](ThirdPartyLicenses.txt).

Copyright (C) 2026 iceman50.

---

*This experimental fork was developed with help from Claude, an AI assistant
made by Anthropic.*
