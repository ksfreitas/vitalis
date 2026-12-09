# ADR-0006: Limit network use to four documented requests: update check, Open-Meteo forecast and geocoding, and ICMP latency

**Status:** Accepted
**Date:** 2026-12-05
**Feature:** vitalis-system-monitor
**Spec:** [spec](../specs/archived/vitalis-system-monitor/spec.md)

## Context

The core readings (CPU, memory, disk, network counters, battery, processes) need no network. Three optional or informational features reach beyond the readings: an update check against GitHub releases (FR-026), a weather module (FR-008a, F1) and a latency probe (FR-006a, F2). FR-026a allows no other network request and requires an ADR for each network use, as telaviva-oled does.

Architecture Decision 12 sets the pattern, copied from telaviva-oled: the core decides when a request is due, builds the URL, and parses, validates and caches the answer. Each shell performs the HTTPS call (WinHTTP on Windows, URLSession on macOS) and hands back the status and body. Latency is an ICMP probe made by `vitalis-sensors`.

## Decision

These are the only network uses of Vitalis. Any other network use needs a new ADR first (FR-026a).

1. **Update check (GitHub releases).** `GET https://api.github.com/repos/<owner>/<repo>/releases/latest`. `<owner>/<repo>` is a build constant. It runs only when About opens or when the user presses "Check now". While the constant is empty, About shows "not configured" and no request is made. A `tag_name` of `vX.Y.Z` or `vX.Y.Z.W` is compared with the running version. A success is cached for 6 hours and a failure for 30 seconds. The check only informs: it shows the remote version and never downloads or installs anything. There is no check at launch, no timer and no setting to turn it off.
2. **Weather forecast (Open-Meteo).** `GET https://api.open-meteo.com/v1/forecast?latitude=<lat>&longitude=<lon>&current=temperature_2m,weather_code,relative_humidity_2m,wind_speed_10m&timezone=auto`. Coordinates are sent with 4 decimals. It runs every 30 minutes while weather is enabled, which is off by default. The response is cached in `state.json`. Any other HTTP status, a 15-second timeout set by the shell, or JSON without `current` shows "—" with reason `offline`. The retries then wait 5 minutes, then 15 minutes, then the normal 30 minutes. The About page carries the Open-Meteo attribution under CC BY 4.0 (F1).
3. **Place search (Open-Meteo geocoding).** `GET https://geocoding-api.open-meteo.com/v1/search?name=<urlencoded>&count=5&language=<pt|en>&format=json`. It is sent only when the user searches for a city in Settings, and `language` follows the system language (`pt` or `en`). Up to five results are listed for the user to choose from. The chosen place (name, country, latitude, longitude) is stored in `settings.json`. The contracts define neither a cache nor a retry for this request, because each search is one user action.
4. **Latency probe (ICMP).** One echo every 10 seconds while latency is enabled, which is off by default. Each probe has a 32-byte payload and a 1-second timeout. The target is the default gateway, re-resolved from the default route on each network change, or a host the user types. Windows uses `IcmpSendEcho2`, which needs no administrator rights. macOS uses an unprivileged ICMP datagram socket. After 3 consecutive timeouts the reading shows "—" with reason `offline`, and the probe moves to a backoff state until one probe succeeds.

**Data that leaves the machine**

- Update check: one HTTPS request with `User-Agent: Vitalis/<version>`. It carries no account, token, cookie or query string, and no device or install identifier.
- Weather: the coordinates of the place the user chose, rounded to 4 decimals. No device location is used (F1).
- Geocoding: the city text the user typed.
- Latency: ICMP echoes to the gateway, which is on the local network, or to the host the user typed.

The network peer necessarily sees the client IP address and the destination, as with any network request. The app cannot avoid that.

**Scheduling and idle behavior.** With default settings the app makes no network request: weather and latency are off, and the update check runs only when About opens. Disabling a feature releases its thread, timer or probe, and nothing keeps running. While offline, enabled weather and latency show "—" and retry on the bounded schedule above, never in a tight loop.

**Verification.** SC-014 is checked with a network capture over a full session on each platform. It must show only the update check, plus latency and weather traffic when, and only when, those are enabled. The capture is recorded under `specs/archived/vitalis-system-monitor/validation/`.

## Alternatives Considered

- A Rust HTTP client with TLS in the core: rejected (Decision 12). It adds a large dependency tree and certificate handling. Both shells already provide HTTPS through WinHTTP and URLSession.
- Device location for weather: rejected (F1). It would send the machine's position without the user choosing a place. The user types a city instead.
- Other weather providers: not adopted. F1 chose Open-Meteo because it is free, needs no API key and is open data under CC BY 4.0. The specs record no other candidate.
- Checking for updates at launch, on a timer, or with an opt-out setting: rejected by FR-026, which allows the check only when About opens or on "Check now".
- Downloading or installing updates: rejected by FR-026.
- Persisting the update result: not done. The storage list in `architecture.md` names no store for it.

## Consequences

- The four uses above are the app's only network traffic. Adding a fifth needs an ADR and an update to SC-014's capture.
- Weather and latency are off by default (Q9). When enabled, they add requests on their own schedules.
- No new dependency: HTTPS uses the platform stacks (WinHTTP, URLSession) and ICMP uses the operating system's APIs.
- The request sources are visible to GitHub, Open-Meteo, the local gateway or the user's host. The app cannot hide the client IP address.
- If a macOS sandbox is ever added, the HTTPS uses need `com.apple.security.network.client`. Whether the ICMP datagram socket needs an entitlement under a sandbox is unverified.

## Non-Obvious Constraints

- `<owner>/<repo>` stays empty until the repository is set. The update check cannot find a release until then, and the first release must carry a `vX.Y.Z` tag.
- The unauthenticated GitHub API allows 60 requests per hour per IP, shared behind a NAT. That is why the update check has a 6-hour success cache, a 30-second failure cache and a distinct "rate limited" state for HTTP 429. The core handles 200, 404, 403 and 429 separately (plan T048).
- The core validates the tag and builds the release link itself as `https://github.com/<owner>/<repo>/releases/tag/<tag>`, instead of trusting the server's `html_url`, as telaviva-oled does.
- The contracts name the `User-Agent` only for the update check. This ADR applies `User-Agent: Vitalis/<version>` to every HTTPS request, so the weather and geocoding requests must set it too. If they do not, this ADR must be amended.
- On Windows, WinHTTP has no single total deadline. Its timeouts are per phase (resolve, connect, send and receive), and a black-holed network can take about 14 seconds to fail.
- A host the user types may lie outside the local network, so its echoes leave it. The default target, the gateway, is on the local network.

## Amendment 2026-12-06: weather and geocoding removed

By owner decision on 2026-12-06, the weather module (the Open-Meteo forecast, FR-008a, F1) and the place search (Open-Meteo geocoding, used only by the weather module) are removed from the product. They never ship. Decision items 2 and 3 above no longer apply, and neither do the weather and geocoding parts of "Data that leaves the machine", of the scheduling, verification and consequences notes, and of the User-Agent constraint. The only network uses of Vitalis are the update check (item 1) and the ICMP latency probe (item 4). The original text above is kept unchanged.

## Amendment 2026-12-06: DNS lookup of the latency host name

Item 4 names the ICMP echoes as the latency probe's traffic. When the latency target is a host name, the probe also needs an IPv4 address for it, so the platform resolver sends a DNS query for the name. This query is part of the latency probe's network use. The original text above is kept unchanged. What the Windows code does (`crates/vitalis-sensors/src/windows/latency.rs`):

- **When.** Only while latency is enabled, on the latency worker thread, and only when the target is a host name. A DNS query is never made for `gateway`, which is the next hop read from the routing table with `GetBestRoute2`, a query that sends nothing, or for an IPv4 literal. Nothing is looked up while latency is off.
- **What is looked up.** The configured host name only, through `GetAddrInfoW` with an IPv4-only hint, that is, the platform resolver. No other name is queried, and no reverse lookup is made.
- **How long the address is kept.** The address is used for 5 minutes (`DNS_TTL`). After that the name is looked up again at the next probe. A changed target name is looked up at once. Turning latency off releases the kept address, so turning it on again looks the name up again. The 5-minute TTL, instead of a lookup for every probe, is the cheaper choice: a per-probe lookup would query the name every 10 s, and the cost is that a host which moves is followed up to 5 minutes late.
- **After a failed lookup.** A failed lookup is not kept. It counts as a failed probe, and the next probe asks the resolver again, after the interval that the failure count gives (see Backoff below). While the name does not resolve and latency stays enabled, the query is therefore sent once per backed-off interval, which is 10 s, then 20 s, then 40 s, and 60 s from then on. The reading shows "—" with reason `offline` after 3 failed probes, as item 4 says.
- **Timeouts.** The lookup has no timeout of its own: the resolver's timeouts apply, and the 1 s echo timeout does not bound it. Turning latency off does not wait for a lookup in flight: it returns at once, and the worker finishes the lookup and then ends by itself. Dropping the probe waits for the worker for at most 2 s and then detaches it, so a lookup still in flight then runs to its end on its own.
- **Backoff.** The backoff applies to the probe as a whole, so to its echoes and to its name lookups. Up to two failed probes in a row, the interval between probes is 10 s. From the third failed probe on, it doubles with each further failure: 20 s after the third, 40 s after the fourth, and 60 s after the fifth and each later one. A failed lookup counts as a failed probe. One successful probe returns the interval to 10 s. A new target or a new start probes at once and begins the count again.
- **What leaves the machine.** The DNS query carries the host name the user typed. It goes to the DNS servers that the machine uses, which see the name and the client address, as with any DNS query.
- **Verification.** The SC-014 capture of a session must show these DNS queries when latency is enabled with a host name target, and none when the target is `gateway` or an IPv4 address or when latency is off. The capture is recorded under `validation/` only after it is run (T112, not yet run).

## Amendment 2026-12-06: end state

Two network uses remain: the update check (item 1) and the ICMP latency probe (item 4), with the DNS lookup of a host name described above. Weather and geocoding (items 2 and 3) were removed before any release, so they never shipped.

## Amendment 2026-12-07: battery source removed

The battery source was removed by owner decision on 2026-12-06. Line 10 lists battery among the core readings. It is not one now (`crates/vitalis-sensors/src/lib.rs:95`). The original text above is kept unchanged.

## Amendment 2026-12-07: update check cache not enforced

The 6-hour success cache and the 30-second failure cache in item 1 are not enforced. The core never uses the cache to decide whether a request is due, and every check that the user starts is sent.

- `crates/vitalis-core/src/net/update.rs:5-7` says that the core keeps no cache window. No helper that read a cache window (`is_due`, `user_agent`) remains in that file.
- The core stores the outcome as `update_cache` in `state.json` when its handle has a sampler, which is the resident role (`crates/vitalis-core/src/engine.rs:765-769`, `engine.rs:227-235`). Nothing reads that record to limit a request. So line 43 ("Persisting the update result: not done") no longer holds, but the stored record limits nothing.
- The About page makes the request when it loads and on "Check now" (`native/windows/VitalisSettings/AboutPage.xaml.cpp:383`, `:397-424`, `:451`). The worker calls `UpdateChecker::Check` (`native/windows/Platform/UpdateChecker.cpp:33-53`), which sends the GET without any cache check.

The server-side limit still applies: HTTP 403 and 429 map to `rate_limited` (`update.rs:227-232`). The original text above is kept unchanged.

## Amendment 2026-12-07: redirects of the update check

Item 1 describes the update check as one HTTPS request. It is one request chain: the request and the redirects that WinHTTP follows. The transport sets the redirect policy to `WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP` (`native/windows/Platform/WinHttpGet.cpp:74-78`, `DefaultRequestPolicy` at `:118-122`). Under that policy:

- a redirect from https to http is refused;
- a redirect to another https host is followed. The code does not check that the target is `api.github.com`, and it sets no limit on the number of redirects;
- cookies are off (`WinHttpGet.cpp:68-73`), and certificate validation stays on (`:67`).

The About page uses this transport (`native/windows/VitalisSettings/AboutPage.xaml.cpp:421`, `native/windows/Platform/UpdateChecker.cpp:23-26`, `native/windows/Platform/WinHttpGet.cpp:224-233`). The SC-014 capture, which covers the hosts the chain reaches, is recorded as Pass (`specs/archived/vitalis-system-monitor/validation/windows-checklist.md`, SC-014). This amendment records the code. It does not restrict the redirects. The original text above is kept unchanged.

## Amendment 2026-12-07: single-label host names in the latency probe

A host name with one label, such as `router`, passes the target check (`crates/vitalis-sensors/src/windows/latency.rs:135-151`). The probe resolves it with `GetAddrInfoW` and an IPv4 hint (`latency.rs:278-294`). The code does not reject single-label names, and it does not turn off the name services that Windows may use for them.

For a single-label name, the Windows resolver can send LLMNR or NetBIOS name queries on the local link as well as DNS queries.

 The DNS amendment above, which says that only the configured name goes to the DNS servers, does not cover those queries. Single-label names stay allowed, because the specification allows a host name. Whether the local-link queries reach the wire is for the SC-014 capture to show. That capture is recorded as Pass (`specs/archived/vitalis-system-monitor/validation/windows-checklist.md`, SC-014). The result is in that record, not in this ADR. The original text above is kept unchanged.
## Amendment (2026-12-08): the macOS latency probe resolves its target with getaddrinfo

The macOS latency probe resolves a host name target with `getaddrinfo`, with an IPv4-only hint (`crates/vitalis-sensors/src/macos/latency.rs:19` and `:528-548`). It is the same use as the Windows resolver of the amendment of 2026-12-06 above: only while latency is enabled, only for a host name target, and only for the configured name. The address is kept for 5 minutes, a failed lookup is not kept, and the backoff of the probe is the same. The single-label rule of the amendment of 2026-12-07 applies as well; what a macOS resolver sends on the local link for a one-label name has not been checked on a Mac. This is no new network use: the update check and the ICMP latency probe remain the only ones. The original text above is kept unchanged.

## Amendment (2026-12-08): automatic update check on by default on macOS

By owner decision on 2026-12-08, the macOS app runs the update check by itself, and the check is on by default. Windows is unchanged and keeps the manual check only. On macOS, three statements above no longer hold: "There is no check at launch, no timer and no setting to turn it off" (item 1), and "With default settings the app makes no network request: weather and latency are off, and the update check runs only when About opens" (Scheduling and idle behavior). The original text above is kept unchanged. The macOS rules are these:

- **Default and switch.** The check is on by default. The user turns it off with one switch in About. A choice the user has already stored is kept: the default is registered with `defaults.register`, which applies only while the key is unset (`native/macos/Vitalis/Settings/ShellSettings.swift`).
- **Schedule.** The app tick drives the check, and the check has no timer of its own. Each tick is one date comparison until a check is due. At most one attempt runs every 6 hours. The attempt time is stored before the request, so a failed attempt, or a build without a repository, also waits 6 hours.
- **Request.** It is the request of item 1: a GET to `https://api.github.com/repos/<owner>/<repo>/releases/latest`, through the same path as the manual check. While the build constant `UPDATE_REPOSITORY` is empty (`crates/vitalis-core/src/net/update.rs`), the core gives no URL and no request is sent. This amendment does not check the redirect policy of the macOS transport. The amendment of 2026-12-07 covers the redirects of the Windows transport only.
- **Scope.** The check only informs. It shows the remote version and never downloads or installs anything. With the switch off, nothing is read from the core and nothing is sent.
- **Data that leaves the machine.** With the switch on, the update check sends at most one request every 6 hours while the app runs. The GitHub peer sees the client IP address, which the app cannot avoid. Latency stays off by default, as before. The weather module was removed by the amendment of 2026-12-06.
- **Status.** Implemented on macOS and verified on hardware. The SC-014 network capture of a macOS session is recorded as Pass (`specs/archived/vitalis-system-monitor/validation/macos-checklist.md`).

Windows keeps the update check on About only, on opening it or on "Check now", as item 1 says.

## Amendment 2026-12-08: update check repository set

The build constant `UPDATE_REPOSITORY` in `crates/vitalis-core/src/net/update.rs` is set to `ksfreitas/vitalis`. The update check of item 1 is therefore active, with the request `https://api.github.com/repos/ksfreitas/vitalis/releases/latest`, in:

- the macOS build released as v0.1.0, and
- a Windows build made from the same source, which keeps the manual check only.

The request, the cache and the rules of item 1 and of the earlier amendments do not change. While the constant is empty, the core still gives no URL, no request is sent, and About shows "not configured". This amendment does not check the redirect policy of the macOS transport. The amendment of 2026-12-07 covers the redirects of the Windows transport only. The original text above is kept unchanged.
