# Security policy

Only the latest release gets security fixes.

## Report a problem

Please don't open a public issue. [Report it privately](https://github.com/Tony-Emad/TonyOS/security/advisories/new) with the version, the steps and what an attacker could do.

## Good to know

- The web panel uses plain HTTP on your local network. Set a strong password and don't open it to the internet.
- The API token and the web password are stored on the device. They are not written to SD card backups.
- The device's flash is not encrypted: someone who holds the board can read it.
- TonyX uses an encrypted Bluetooth link and signed commands. Details: [ARCHITECTURE.md](docs/tonyx/ARCHITECTURE.md#security-model)
