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
- **Optional configuration UI.** A standalone PyQt6 manager for setup, listeners,
  registered users, and plugins. It has no effect on the normal build. See
  [adchpp-ui/README.md](adchpp-ui/README.md).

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

To run from the build directory:

```sh
cd build/experimental/release-default-x64/bin/
mkdir -p config scripts
cp -r ../../../../plugins/Script/examples/. scripts/
cp -r ../../../../etc/. config/
./adchppd -c ./config
```

## First-time setup

`Setup.cmd` (in the program folder of a Windows install, `windows/Setup.cmd` in
the source tree) and `linux/setup.sh` ask for every hub, network, TLS, plugin and
policy option, write the configuration files, and create the first
administrator. They include an IP helper that analyzes your IPv4 and IPv6
addresses and says whether HBRI makes sense for your network. Answers can also
come from a file, for unattended setups. See
[docs/first_time_setup.md](docs/first_time_setup.md).

The upstream ADCH++ releases are available from
[SourceForge](https://sourceforge.net/projects/adchpp); the experimental
version is built from this repository.

## Documentation

- [First-time setup](docs/first_time_setup.md): the setup wizard, the IP helper
  and every answer key.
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
