# Public API

## Purpose

This page is the consumer-facing reference for the C ABI of `vitalis-core`, which the Windows and macOS shells call. The header is [`include/vitalis_core.h`](include/vitalis_core.h), and the contract behind it is in [`specs/vitalis-system-monitor/contracts.md`](specs/vitalis-system-monitor/contracts.md). The ABI version is `1` (`VT_CORE_ABI_VERSION`).

This page is a skeleton. Each section below is filled in from the header and the contract when the matching part of the ABI is implemented.

## Status codes

Not yet defined: the return codes will be listed here with their meaning once the header defines them.

## Types

Not yet defined: the structs and enums, such as the frame and reading types, will be listed here with their sizes and field offsets.

## Lifecycle

Not yet defined: the create, configure and destroy calls will be described here in the order a shell must use them.

## Hot path

Not yet defined: the per-tick call and the lifetime of the frame it returns will be described here.

## Cold paths

Not yet defined: the calls below return JSON or typed buffers that the shell frees with `vt_buffer_free`.

### Layout

Not yet defined: the layout call and its JSON will be described here.

### Panel

Not yet defined: the panel selection and panel detail calls will be described here.

### History

Not yet defined: the history query and its binary encoding will be described here.

### Capabilities

Not yet defined: the capabilities JSON and its probe results will be described here.

## Settings

Not yet defined: the settings calls, such as `vt_settings_update` and `vt_settings_reload`, and their typed validation errors will be described here.

## Optional network

Not yet defined: the request and response pairs for the optional features will be described here, each one only after its ADR is accepted.

### Weather

Not yet defined: `vt_weather_request` and `vt_weather_response` will be described here.

### Geocoding

Not yet defined: `vt_geocode_request` and `vt_geocode_response` will be described here.

### Update

Not yet defined: `vt_update_evaluate` will be described here.

## Diagnostics

Not yet defined: the diagnostic ring and the call that drains it will be described here.

## Threading rules

Not yet defined: the one-thread-per-handle rule and the shutdown order will be described here in full.
