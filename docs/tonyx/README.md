# TonyX — setup, use and status

TonyX shows a Mac's status on the TonyOS panel and runs the Mac's registered projects and actions from it.
- Architecture: [ARCHITECTURE.md](ARCHITECTURE.md)
- Wire format: [PROTOCOL.md](PROTOCOL.md)

## Build and install

**TonyOS** (board): `make flash`. Simulator: `make sim`. The app is **TonyX** in the app drawer.

**TonyX for Mac** (macOS 14+, Swift 5.9+):

```sh
cd companion/TonyX
scripts/build_app.sh                       # -> build/TonyX.app (signed with your Apple Development identity if you have one)
cp -R "build/TonyX.app" /Applications/
open "/Applications/TonyX.app" # menu bar icon, no Dock icon
```

Use a real signing identity so macOS keeps permissions and Keychain access between builds:
`CODESIGN_IDENTITY="Apple Development: …" scripts/build_app.sh`

## Pairing

1. On TonyOS: TonyX → settings (top right) → turn **TonyX** on. It advertises as `TonyX`.
2. Open TonyX for Mac. It finds the board, and TonyOS shows a 6-digit code. Type it into the macOS Bluetooth prompt. This is the encrypted BLE bond.
3. The Companion asks TonyOS to pair. Tap **Allow** on TonyOS. The Mac gets its key, which is kept in the Keychain on the Mac and in NVS on TonyOS (never in SD backups).
4. After that the Companion reconnects by itself, including after sleep.

Forget a Mac with TonyX settings → Forget this Mac, or Companion → Settings → Device → Forget TonyOS.

## Claude Code and Codex usage

| | Source | Shows |
|---|---|---|
| Claude Code limits | Status line JSON (`rate_limits.five_hour / seven_day`) through the relay | Session (5hr) %, Weekly (7 day) %, reset times |
| Claude Code tokens | Claude Code's own session logs (`~/.claude/projects/**.jsonl`) | Tokens today (input / output / cache), last 5 hours, replies, model |
| Claude session | Status line JSON (`context_window`, `cost`) | Context use, estimated session cost |
| Codex | Codex CLI session logs (`rate_limits`, `token_count`) | Plan, 5-hour limit and Weekly limit (% left), credits, tokens today |

Reset times show as "5:39 PM · in 2 h 14 min" for both windows of both tools. A window that has fully reset with no use since has no reset time yet (its next window opens with your next message), so it shows "Starts with your next use".

**Turn on the Claude relay once:** TonyX on the Mac → **Turn on** in the Claude card (or Settings → AI → Install relay). This sets Claude Code's `statusLine` to `/Applications/TonyX.app/Contents/MacOS/TonyX --claude-statusline`. The relay saves only the limits, model, context and cost, and prints a short status line. If you already have a status line, it is not replaced; the button tells you how to set it yourself. Limits appear after Claude Code's next reply, and only for claude.ai Pro / Max / Ultra plans.

No cookies, private endpoints or passwords are used. Token counts are local activity, not quota.

## Registering projects

Edit `~/Library/Application Support/TonyX/config.json` (Companion → Settings → Projects → Open config.json). `config.example.json` next to it shows every field: projects, repos, testSuites, builds, workflows, quickApps, permissions, envProfiles, profiles.
- Executables need absolute paths. Arguments are an array; there is no shell.
- Invalid entries are listed in Settings and skipped.
- The file reloads when it is saved.

## Screen

TonyOS opens TonyX as the full-screen **Glance**: everything on one screen. Tap a tile for its detailed tab; tap the top bar for all tabs. TonyX keeps the screen on and undimmed while it is open.

## Known limitations

- **No supported macOS API:** CPU/GPU temperature, GPU load and other apps' notifications. These show as unavailable.
- **Top processes:** only this user's processes. Others need root.
- **Claude limits:** need the status-line relay and a claude.ai plan. They update only when Claude Code replies. After a window resets with no new reply, usage shows 0%.
- **Codex limits:** come from Codex's last run.
- **One Mac per panel:** pairing again replaces the earlier Mac.
- **Remote name:** with TonyX on, the phone remote also sees the name `TonyX`.
- **Ad-hoc signing:** each rebuild may ask again for Keychain / Accessibility access.

## Roadmap

- Pick between several boards in the Companion.
- Edit projects in the Companion's UI.
- Log streaming to TonyOS.
- Per-command confirmation on the Mac.
- Notarized release build.
- OTA of TonyOS from the Companion.
