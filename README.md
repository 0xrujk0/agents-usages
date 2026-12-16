# agents-usages

Shows your remaining Codex and Claude subscription quotas (5-hour and 7-day windows) on a
LILYGO T5 4.7" S3 e-ink board. The board reads the quotas **directly over Wi-Fi** and renews its
own OAuth tokens. No server and no always-on computer is needed.

> **Disclaimer:** this uses internal, unofficial provider endpoints that can change or break at
> any time. It is not affiliated with OpenAI or Anthropic. Tokens are stored unencrypted in the
> board's NVS flash, so anyone with physical access to the board can read them.

## Requirements

- LILYGO T5 4.7 S3 (hardware revision V2.4)
- Node.js >= 22 and [PlatformIO](https://platformio.org/) (`pio`)
- macOS for the provisioning scripts (they can read the Claude login from the Keychain)

## Setup

1. Build and flash the firmware. The board must be awake, or in bootloader mode (hold
   `STR_IO0`, press `RST`, release `STR_IO0`):

   ```sh
   npm run firmware:build
   npm run firmware:flash -- --upload-port /dev/cu.usbmodemXXXX
   ```

2. Create a **separate** login for the board. The board rotates its refresh tokens itself, so
   it must not share a login with your desktop clients:

   ```sh
   CLAUDE_CONFIG_DIR=~/.claude-lilygo claude      # then /login
   CODEX_HOME=~/.codex-lilygo codex login
   ```

3. Send Wi-Fi settings and the logins to the board over USB:

   ```sh
   DEVICE_PORT=/dev/cu.usbmodemXXXX npm run provision:device -- --separate --wifi
   ```

   Do not use these two logins anywhere else afterwards; your copy becomes invalid after the
   board's first token rotation. A second `--separate` run is refused without `--force`.
   Do not install the launchd job (`provision:install`) in this mode.

## Re-login (display shows "login expired")

Log in again in the separate directory, then push only that provider (the board must be awake:
press `RST`, scripts wait for the USB port). `--force` is required because the board already
owns a login:

```sh
CLAUDE_CONFIG_DIR=~/.claude-lilygo claude      # then /login   (or: CODEX_HOME=~/.codex-lilygo codex login)
DEVICE_PORT=/dev/cu.usbmodemXXXX npm run provision:device -- --separate --only=claude --force
```

Use `--only=codex` for Codex.

## Diagnostics

```sh
DEVICE_PORT=... npm run device:status          # clock, battery, tokens, last quotas
DEVICE_PORT=... npm run device:refresh-test    # force a token refresh (-- codex|claude)
DEVICE_PORT=... npm run device:diag            # usage HTTP status and token claims
```

None of these print tokens or the Wi-Fi password. See [HANDOFF.md](HANDOFF.md) for the design
notes, verified/unverified behaviour and known quirks.

## Project layout

- `firmware/src/main.cpp`: the whole firmware. `firmware/src/fonts/`: generated fonts (DejaVu
  Sans with diacritics). `firmware/src/icons.h`: Claude and OpenAI logos (Simple Icons, CC0).
- `firmware/scripts/ca_bundle.py`: builds the CA bundle (`firmware/generated/` is git-ignored).
- `scripts/`: USB provisioning and diagnostics.

The display text is in English.

## License

MIT, see [LICENSE](LICENSE).
