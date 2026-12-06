<!-- Copyright (C) 2026 iceman50. Licensed under GPL-3.0-or-later. -->

# First-time setup

`Setup.ps1` (Windows) and `setup.sh` (Linux) ask for every hub, network, TLS,
plugin and policy option, write the configuration files for you, and create the
first administrator. They include an **IP helper** that looks at your network
and tells you whether IPv6 and HBRI make sense for this hub.

| Platform | Run | From |
|---|---|---|
| Windows | `Setup.cmd` (double-click) or `.\Setup.ps1` | the ADCH++ program folder |
| Linux | `linux/setup.sh` | anywhere; it finds `adchppd` in the current folder, the parent of `linux/`, or asks |

Windows PowerShell 5.1 or newer is needed on Windows. Linux needs bash 4+;
`openssl` is used for certificates, and `ip` and `curl` (or `wget`) for the IP
helper, if present.

Press Enter at any question to accept the value in brackets. Nothing is written
until you confirm the summary. Every file the script replaces is first copied to
`config/backup-<date>-<time>/`, and an existing account list is never replaced
unless you pass `-Force` / `--force`.

## What it configures

- **Hub:** name, description, owner, website, network, topic.
- **Network:** port, IPv4 and IPv6 listeners, bind addresses, the addresses
  clients use to reach the hub, and TLS (a new self-signed certificate, or your
  own files).
- **Plugins:** Script, Bloom, HBRI, RTF0 and BBS0, with their settings: the HBRI
  validation addresses and token lifetime, and the first BBS0 board with its
  permissions and limits.
- **Lua scripts:** which of the bundled scripts to load (bans, guard, operator
  commands, bot, history, texts, community), and the hub policy: maximum
  unregistered users, self-registration, nick changes, operator level, minimum
  levels to chat, download and search, the bot's name and the history sizes.
- **Limits:** command size, buffers, overflow and login timeouts (asked only if
  you choose to review them).
- **Texts:** message of the day, rules and about text.
- **First administrator:** nickname, level and password.
- **Extras:** a Windows Firewall rule and Windows service (elevated prompt
  needed), or the matching firewall commands and a systemd unit on Linux.

Settings that are not asked, for example the per-feature limits of the guard
script, keep their defaults; change them later with `+cfg` in the hub.

## The IP helper

The helper runs inside the wizard before the network questions, or on its own:

```
.\Setup.ps1 -IpHelper
linux/setup.sh --ip-helper
```

It lists the addresses of this machine and classifies each one: IPv4 loopback,
link-local, private, carrier-grade NAT (100.64.0.0/10) or public; IPv6 loopback,
link-local, unique-local or global. **Temporary (privacy) IPv6 addresses are
ignored**, because they change and a hub needs a stable address.

If you agree, it asks an outside service (`api.ipify.org` and `api6.ipify.org`)
for your public IPv4 and IPv6 addresses. This is **off by default** and sends a
request from this machine to that service; nothing else is sent. A public IPv4
address that is not on this machine means the hub is behind NAT, and the router
has to forward the port.

It then gives a verdict:

- **Dual-stack with public addresses:** HBRI is recommended, and the helper
  suggests the `BindAddress4`/`BindAddress6` and `HubAddress4`/`HubAddress6`
  values.
- **Private IPv4 plus unique-local IPv6:** HBRI works for clients on the same
  network, not for the internet.
- **Only one address family:** HBRI needs IPv4 and IPv6 on the same port, so it is
  not enabled.

If you name the hub by a DNS name, the wizard resolves it and warns about a
missing A or AAAA record, or a record that does not match the public address.
It also warns if the port is already in use.

The scripts cannot test whether the hub is reachable from outside. Forward the
TCP port on the router for IPv4, allow it inbound in the IPv6 firewall, and test
from another network.

## Unattended setup

For several hosts, or to repeat a setup, put the answers in a file and run:

```
.\Setup.ps1 -Answers hub.conf -NonInteractive
linux/setup.sh --answers hub.conf --non-interactive
```

Without `-NonInteractive`, anything the file does not answer is asked. With it,
the defaults are used. The same file works with both scripts apart from the
paths. An unknown key or an invalid value stops the script before it writes
anything.

The file has one `key=value` per line. Blank lines and lines starting with `#`
are ignored. Text values are taken as written, so no quoting is needed.

The administrator password is **not** taken from a command-line argument. Give
it through the `ADCHPP_ADMIN_PASSWORD` environment variable (preferred) or an
`admin_password` line, and protect that file.

```
# hub.conf
hub_name=Lan Hub
port=2780
ipv4_enabled=1
ipv6_enabled=1
hub_address4=hub.example.org
hub_address6=hub.example.org
tls_enabled=1
tls_common_name=hub.example.org
plugin_hbri=1
admin_nick=boss
```

## Answer keys

Booleans are `1`/`0` (also `y`/`n`, `yes`/`no`, `true`/`false`). Defaults shown
are used with `-NonInteractive` when the key is missing.

| Key | Default | Meaning |
|---|---|---|
| `program_dir` | folder containing `adchppd` | where the hub and plugin libraries are |
| `config_dir` | `<program_dir>/config` | configuration directory (absolute on Linux) |
| `script_dir` | `<program_dir>/Scripts` | where the Lua scripts are |
| `cert_dir` | `<program_dir>/certs` | TLS files |
| `hub_name` | `ADCH++` | hub name |
| `hub_description` | `ADCH++ hub` | description |
| `owner`, `website`, `network`, `topic` | empty | shown to users and hub lists |
| `log_enabled` | `1` | write a log |
| `log_file` | `<program_dir>/logs/adchpp%Y%m.log` | log file, strftime patterns allowed |
| `port` | `2780` | TCP port for IPv4 and IPv6 |
| `ipv4_enabled` | `1` | listen on IPv4 |
| `ipv6_enabled` | `1` if an IPv6 address was found, else `0` | listen on IPv6 |
| `bind_address4` / `bind_address6` | `0.0.0.0` / `::` | addresses to bind |
| `hub_address4` / `hub_address6` | best address found | addresses (or names) clients use |
| `tls_enabled` | `1` | use TLS |
| `tls_min_version` | `2` | `2` = TLS 1.2, `3` = TLS 1.3 |
| `tls_generate` | `1` | create a self-signed certificate (needs OpenSSL) |
| `tls_common_name` | first hub address | certificate name |
| `tls_certificate`, `tls_private_key`, `tls_trusted_path` | in `cert_dir` | your own files when `tls_generate=0` |
| `plugin_script`, `plugin_bloom`, `plugin_rtf0`, `plugin_bbs0` | `1` | load the plugin |
| `plugin_hbri` | `1` only with public IPv4 and global IPv6 | load HBRI; needs both listeners |
| `hbri_address4` / `hbri_address6` | the hub addresses | HBRI validation endpoints |
| `hbri_token_lifetime` | `20` | seconds, 2-120 |
| `script_bans`, `script_guard`, `script_op`, `script_bot`, `script_history`, `script_texts`, `script_community` | `1` | load the script (`access.lua` is always loaded) |
| `max_users` | `-1` | unregistered users allowed; `-1` unlimited |
| `allow_reg` | `1` | users may register with `+mypass` |
| `allow_nick_change` | `1` | registered users may use another nick |
| `op_level` | `3` | minimum operator level |
| `min_chat_level`, `min_main_chat_level`, `min_download_level`, `min_search_level` | `0` | minimum levels |
| `announce_cfg` | `1` | announce setting changes in main chat |
| `pass_in_list` | `0` | show lower-level users' passwords in `+listregs` |
| `send_version` | `1` | show version and host OS at login |
| `bot_name`, `bot_description`, `bot_email` | `Bot`, empty, empty | hub bot |
| `history_max`, `history_default`, `history_connect` | `500`, `50`, `10` | chat history sizes |
| `bbs0_board_name`, `bbs0_board_title`, `bbs0_board_description` | `general`, `General discussion`, `Anything about this hub` | first board |
| `bbs0_board_subscribe`, `bbs0_board_post` | `guest`, `registered` | who reads / posts (`guest`, `registered`, `operator`, `superuser`, `owner`, `none`) |
| `bbs0_max_posts`, `bbs0_post_interval`, `bbs0_max_subscriptions`, `bbs0_compact_every` | `5000`, `60`, `8`, `256` | BBS0 limits |
| `advanced` | `0` | ask for the limits below |
| `max_command_size`, `buffer_size`, `max_buffer_size`, `overflow_timeout`, `overflow_limit`, `disconnect_timeout`, `log_timeout` | `32768`, `4096`, `65536`, `60000`, `25`, `10000`, `10000` | connection limits; used even when `advanced=0` if given |
| `motd`, `rules`, `about` | empty | text files; write `\n` for a line break |
| `admin_create` | `1` | create the first administrator |
| `admin_nick`, `admin_level` | `admin`, `10` | the account |
| `admin_password` | none | prefer `ADCHPP_ADMIN_PASSWORD` |
| `ip_lookup` | `0` | ask an outside service for the public addresses |
| `open_firewall` | `0` Windows / `1` Linux | Windows: add a firewall rule; Linux: print the commands |
| `install_service` | `0` | Windows: install the service; Linux: write a systemd unit |

## Notes

- Paths in the generated configuration are always absolute, so a service or a
  different working directory still finds everything.
- The private key is written unencrypted so the hub can start unattended. Limit
  who can read it.
- Account passwords are stored the way `FirstReg` stores them.
- Run it again to change the configuration. It does not read the existing files
  back, so give the answers again; your old files are in the backup folder.
- The Linux service file is written next to `adchppd` and not installed. Copy it
  to `/etc/systemd/system/` yourself, and add `User=` to run as a dedicated
  account.
