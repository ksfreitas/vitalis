# ADR-0006: Limit network use to four documented requests: update check, Open-Meteo forecast and geocoding, and ICMP latency

**Status:** Accepted
**Date:** 2026-12-05
**Feature:** vitalis-system-monitor
**Spec:** [spec](../specs/vitalis-system-monitor/spec.md)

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

**Verification.** SC-014 is checked with a network capture over a full session on each platform. It must show only the update check, plus latency and weather traffic when, and only when, those are enabled. The capture is recorded under `specs/vitalis-system-monitor/validation/`.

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
</content>
