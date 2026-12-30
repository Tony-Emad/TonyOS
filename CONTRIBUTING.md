# Contributing to TonyOS

Thanks for helping! Bug reports, ideas, documentation and code are all welcome.

## Report a bug or suggest an idea

[Open an issue](https://github.com/Tony-Emad/TonyOS/issues/new/choose) and pick a form. For a security problem, follow [SECURITY.md](SECURITY.md) instead.

## Send code

1. Fork the repo and clone it with `--recursive`.
2. Create a branch: `git checkout -b my-change`
3. Make the change and try it in the simulator: `make sim`
4. If you touched `src/hal/esp32/`, also run `pio run`, and test on a real board if you have one.
5. Open a pull request. Say what changed, why, and how you tested it. Add a screenshot for visual changes.

Every pull request builds the simulator and the firmware automatically.

## Code rules

- **Layers:** `hal` → `core` → `ui` → `shell` → `apps`. Each one includes only the layers before it.
- **Hardware** code stays behind `src/hal/hal.h`. Add a simulator version of every new HAL function.
- **UI:** use the widgets in `src/ui/ui.h` and the colors in `theme::p()`, so both themes work.
- **Memory:** only the open page exists. Stop timers on `LV_EVENT_DELETE`.
- **Secrets:** never commit tokens, Wi-Fi passwords, serial numbers or personal paths.
- **TonyX protocol:** when you change it, update both sides and [PROTOCOL.md](docs/tonyx/PROTOCOL.md).

Commit messages follow this style: `feat(apps): add a timer`, `fix(wifi): retry after a failed connect`, `docs: ...`

By contributing, you agree that your work is released under the [MIT License](LICENSE).
