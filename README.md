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
- Firmware build and flash: macOS, Linux and Windows (anything PlatformIO supports).
- Provisioning and diagnostic scripts (`scripts/`): macOS (tested) and Linux (should work, untested;
  needs `stty`, `cat` and access to the serial port, e.g. membership of the `dialout` group).
  Windows is not supported by the scripts; use WSL with the board attached via `usbipd`.
- Port names: `/dev/cu.usbmodemXXXX` on macOS, `/dev/ttyACM0` on Linux (`COM3` on Windows for flashing).
  Without `DEVICE_PORT`, `provision:device` picks the only matching port; set it explicitly if
  you have other USB serial devices (e.g. an audio interface).
- `npm run firmware:build` / `firmware:flash` use POSIX shell syntax; on Windows run
  `pio run -d firmware` and `pio run -d firmware -t upload --upload-port COM3` directly.
- The Claude login is read from the macOS Keychain, or from `$CLAUDE_CONFIG_DIR/.credentials.json`
  (the only source on Linux). `provision:install` (launchd) is macOS-only and optional.

## Setup

1. Build and flash the firmware. The board must be awake, or in bootloader mode (hold
   `STR_IO0`, press `RST`, release `STR_IO0`):

   ```sh
   npm run firmware:build
   npm run firmware:flash -- --upload-port <port>
   ```

2. Create a **separate** login for the board. The board rotates its refresh tokens itself, so
   it must not share a login with your desktop clients:

   ```sh
   CLAUDE_CONFIG_DIR=~/.claude-lilygo claude      # then /login
   CODEX_HOME=~/.codex-lilygo codex login
   ```

3. Send Wi-Fi settings and the logins to the board over USB:

   ```sh
   DEVICE_PORT=<port> npm run provision:device -- --separate --wifi
   ```

   Update the firmware before using this version of the script. It checks for a fresh reply
   from the firmware before sending credentials, even with an explicit port or `--force`.
   Connect only the intended board on first use. After a successful transfer the script saves
   its reported chip ID in `.local/device-id` and refuses a different ID on subsequent runs.
   This guards against accidental port mix-ups. A device imitating the firmware could spoof the ID.
   To switch boards, move `.local/device-id` aside, create fresh logins and repeat step 3
   with `--force`. Check the port first.

   Do not use these two logins anywhere else afterwards; your copy becomes invalid after the
   board's first token rotation. A second `--separate` run is refused without `--force`.
   Do not install the launchd job (`provision:install`) in this mode.

## Re-login (display shows "login expired")

Log in again in the separate directory, then push only that provider (the board must be awake:
press `RST`, scripts wait for the USB port). `--force` is required because the board already
owns a login:

```sh
CLAUDE_CONFIG_DIR=~/.claude-lilygo claude      # then /login   (or: CODEX_HOME=~/.codex-lilygo codex login)
DEVICE_PORT=<port> npm run provision:device -- --separate --only=claude --force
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
