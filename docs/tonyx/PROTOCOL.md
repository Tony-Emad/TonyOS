# TonyX BLE protocol — version 1

TonyOS is the GATT **peripheral**; the Mac (TonyX for Mac) is the **central**.

## GATT

Service `7a6f0101-5e1f-4b3a-9a7c-546f6e794f53`

| Characteristic | UUID | Properties | Direction | Carries |
|---|---|---|---|---|
| Telemetry | `7a6f0102-…` | write without response | Mac → TonyOS | SYS, PROCS, AI, PROJECTS, DEV, CTX |
| Command | `7a6f0103-…` | notify | TonyOS → Mac | WELCOME, READY, CMD, PAIR_KEY, PAIR_DENY, CONFIG, ERROR |
| Response | `7a6f0104-…` | write (with response) | Mac → TonyOS | HELLO, AUTH, ACK, PAIR_REQ |
| Status | `7a6f0105-…` | read, notify | TonyOS → Mac | 4 bytes: `proto, paired, authorized, reserved` |

(`…` = `5e1f-4b3a-9a7c-546f6e794f53`.) Every characteristic needs an encrypted link with MITM protection (LE Secure Connections, passkey shown on TonyOS). The advertised name is `TonyX`, in the scan response.

## Fragments

Every write or notification is one fragment:

| Byte | Field |
|---|---|
| 0 | protocol version = `1` |
| 1 | message type |
| 2–3 | message ID, uint16 little-endian, per sender, wraps |
| 4 | fragment index (0-based) |
| 5 | fragment count (1–64) |
| 6… | payload part |

- Payload per fragment = ATT MTU − 3 − 6.
- A message is at most 8 KB.
- The receiver keeps one message per (type, ID) and drops it if the next fragment is late by more than 2 s. A fragment with an unknown version is dropped, and the peer gets `ERROR proto` once.

## Payload formats

- **SYS** is binary (below).
- Everything else is UTF-8 **records**: lines split by `\n`, fields split by `\t`. The first field of a line is its tag. Senders replace any `\t`, `\n` and `\r` inside a value with a space. A missing number is `-`.

## Messages

| Type | Name | Dir | Payload |
|---|---|---|---|
| 0x01 | HELLO | M→T | `H, proto, app_version, mac_name, mac_nonce(32 hex), key_id(16 hex or -)` |
| 0x02 | WELCOME | T→M | `W, proto, fw_version, key_known(0/1), device_nonce(32 hex), interval_ms` |
| 0x03 | AUTH | M→T | `A, hmac_hex` = hex HMAC-SHA256(key, "PDA1" ‖ device_nonce ‖ mac_nonce) (nonces as raw bytes) |
| 0x04 | READY | T→M | `R, ok(0/1), reason` |
| 0x10 | SYS | M→T | binary, see below |
| 0x11 | PROCS | M→T | `C, pid, name, cpu_x10, mem_mb` (top CPU) / `M, …` (top memory) |
| 0x12 | AI | M→T | provider and window records, see below |
| 0x13 | PROJECTS | M→T | `P, id, name, kind, state, port, uptime_s, exit_code, health, last_error` |
| 0x14 | DEV | M→T | `G` git, `Q` test suites, `B` builds, `W` workflows, `A` quick apps |
| 0x15 | CTX | M→T | `F, bundle_id, app_name, profile` / `V, volume, muted` / `K, capability, 0/1` |
| 0x20 | ACK | M→T | first line `K, cmd_id, status, error`; following lines are data (log lines) |
| 0x30 | PAIR_REQ | M→T | `Q, mac_name` |
| 0x31 | PAIR_KEY | T→M | `K, key(64 hex), key_id(16 hex)` |
| 0x32 | PAIR_DENY | T→M | `D, reason` |
| 0x40 | CMD | T→M | `seq` (uint32 LE) ‖ body ‖ `mac` (first 16 bytes of HMAC-SHA256(key, "PDC1" ‖ mac_nonce ‖ seq ‖ body)); body = `X, cmd_id, action, target, value` |
| 0x41 | CONFIG | T→M | `I, interval_ms` |
| 0x7F | ERROR | both | `E, code, message` |

### Handshake

```
Mac                                TonyOS
 |-- connect, BLE pairing (passkey) -->|
 |-- HELLO (mac_nonce, key_id) ------->|
 |<-------- WELCOME (device_nonce) ----|
 |-- AUTH (hmac) --------------------->|   no key yet: Mac sends PAIR_REQ instead
 |<-------- READY ok -------------------|   TonyOS now accepts telemetry
 |== telemetry (SYS 1 s, others) =====>|
 |<-------- CMD ------------------------|
 |-- ACK accepted -------------------->|
 |-- ACK ok / error ------------------>|
```

Pairing: `PAIR_REQ` → TonyOS asks the user → `PAIR_KEY` (or `PAIR_DENY`) → the Mac stores the key and sends a fresh `HELLO`. Pairing again replaces the earlier Mac.

### SYS (binary, little-endian)

| Off | Type | Field | Unavailable |
|---|---|---|---|
| 0 | u8 | layout = 1 | |
| 1 | u32 | Mac time (unix s) | |
| 5 | u16 | CPU total ×10 | 0xFFFF |
| 7 | u8 | core count N (≤ 32) | |
| 8 | u8×N | per-core % | |
| | u32 | RAM total MB | |
| | u32 | RAM used MB (app + wired + compressed) | |
| | u32 | RAM available MB (free + inactive + purgeable) | |
| | u8 | memory pressure 0 normal / 1 warn / 2 critical | 0xFF |
| | u8 | battery % | 0xFF (no battery) |
| | u8 | battery flags: bit0 charging, bit1 on AC, bit2 present | |
| | u16 | battery minutes to empty/full | 0xFFFF |
| | u32 | disk total, GB ×10 | |
| | u32 | disk free, GB ×10 | |
| | u32 | network download B/s | |
| | u32 | network upload B/s | |
| | u32 | uptime s | |
| | i16 | CPU temperature °C ×10 | 0x7FFF |
| | i16 | GPU temperature °C ×10 | 0x7FFF |
| | u16 | GPU usage ×10 | 0xFFFF |

Temperatures and GPU usage have no supported public macOS API. The Companion always sends "unavailable" for them, and TonyOS shows that state.

### AI records

```
P, provider_id, display_name, status, account_label, synced_at, source, message, style (used / left)
L, provider_id, window_label, used_pct_x10 or -, resets_at or -, window_minutes or -, reset_text
X, provider_id, label, value          (extra rows, e.g. Credits / "0 credits")
T, provider_id, in, out, cache_write, cache_read, replies, last5h_total, last_activity   (tokens today, counted locally)
S, provider_id, model, context_pct_x10 or -, context_tokens or -, context_size or -, session_cost_cents or -
E, provider_id, estimate_text        (locally measured activity: never shown as quota)
```

- `status` is one of `ok`, `unavailable`, `auth`, `error`, `stale`.
- `style`: `used` shows "62%" (Claude), `left` shows "100% left" (Codex).
- `reset_text` is formatted on the Mac ("Resets at 5:40 PM", "Resets Thu, Nov 12 at 9:00 AM").
- `T` and `S` are activity and session facts, never quota.

### DEV records

```
G, repo_id, name, branch, modified, ahead or -, behind or -, last_commit, clean(0/1)
Q, suite_id, name, state, passed, failed, skipped, duration_ms, summary
B, task_id, name, state, duration_ms, last_error, history (e.g. "ssfs": s = ok, f = failed)
W, workflow_id, name, state, confirm(0/1)
A, app_id, name
```

`state` is one of `idle`, `running`, `ok`, `failed`, `stopped`.

### Command actions

| Action | Target | Value |
|---|---|---|
| `proj.start` / `proj.stop` / `proj.restart` / `proj.logs` | project ID | |
| `git.open` | repo ID | |
| `qa.run` / `qa.stop` | suite ID | |
| `build.run` / `build.stop` | task ID | |
| `wf.run` | workflow ID | |
| `app.open` | quick app ID | |
| `media.toggle` / `media.next` / `media.prev` / `media.mute` | | |
| `media.volume` | | 0–100 |
| `nav.back` / `nav.forward` / `nav.reload` / `nav.newtab` | | |
| `mac.lock` / `mac.screenshot` | | |
| `refresh` | `ai` / `all` | |

ACK status: `accepted` (received, running), `ok`, `error`, `denied` (category off on the Mac), `unknown` (no such target or action). TonyOS waits 3 s for the first ACK and retries once with the same command ID. The Mac answers a repeated ID with its earlier result and does not run the command again. Final-result timeouts: 90 s for `proj.*`, 10 s for the rest. Long jobs (tests, builds) report progress through DEV telemetry.
