<!-- Copyright (C) 2026 iceman50. Licensed under GPL-3.0-or-later. -->

# HBRI plugin

This plugin implements the hub side of the unofficial HBRI hybrid IPv4/IPv6
reachability extension. A dual-stack client logs in immediately over its
primary address family. The hub strips the unverified secondary address and
sends an `ITCP` challenge; the client opens a short-lived connection over the
other family and responds with `HTCP`. Only the address observed on that
connection is then published in the client's INF.

The implementation uses single-use, 192-bit cryptographically random tokens
with a configurable lifetime (20 seconds by default). It remembers the secondary UDP port until
validation, supports post-login revalidation, rejects same-family validation
attempts, and never blocks login while validation is in progress. A client may
use the unspecified `I6::` or `I40.0.0.0` value to request validation; these
values are intent markers and are never published as client addresses.

## Configuration

Configure `HBRI.xml` with the shared listening port and set `Enabled="1"`.
Validation addresses may be configured there as IP literals or family-specific
DNS names. DNS names are resolved once during startup and only numeric,
correct-family endpoints are sent in `ITCP`.

`TokenLifetime` (seconds, default 20, limited to 2-120) sets how long a client
has to answer an `ITCP` challenge with `HTCP`. A missing value uses the default.
An invalid value uses the default, and an out-of-range value is clamped; both are
noted in the hub log, which also records the effective lifetime at startup.

```xml
<Settings Enabled="1" Port="2780" TokenLifetime="30"/>
```

### Rejected validations

Every rejected `HTCP` is logged with the remote address and, when the main
session is known, its SID. The token itself is never logged. The status code is
`150` for all of them, except `151` for a validation over the wrong IP protocol.

| Log reason | Meaning | Status text |
|---|---|---|
| bad request | Malformed token, plugin disabled, or wrong connection state | Invalid validation token |
| unknown token | No such token, for example one that was already used | Invalid validation token |
| expired | Answered after the lifetime; the age and limit are logged | Expired validation token |
| session ended | The main session disconnected or changed | Invalid validation token |
| wrong IP protocol | Answered over the same family as the main link | Validation received over the wrong IP protocol |

The preferred listener form keeps the bind and public addresses together:

```xml
<Server Port="2780"
  BindAddress4="0.0.0.0" BindAddress6="::"
  HubAddress4="192.0.2.10" HubAddress6="2001:db8::10"/>
```

When `Address4` or `Address6` is empty in `HBRI.xml`, the corresponding
`HubAddress4` or `HubAddress6` value is used. Existing configurations with two
separate `BindAddress` listeners and both addresses in `HBRI.xml` remain
supported.

Both addresses must lead to the configured ADCH++ listener. The hub advertises
`ADHBRI` only after it has successfully bound IPv4 and IPv6 listeners on the
configured port and resolved both validation endpoints. For an encrypted hub,
both listeners must use the same TLS configuration expected by clients.

References:

- <https://github.com/maksis/adchpp-hbri>
- <https://github.com/janvidar/uhub/issues/79>
