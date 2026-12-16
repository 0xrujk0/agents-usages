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
  needs `stty` and access to the serial port, e.g. membership of the `dialout` group).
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

   The password prompt hides input. Press Enter for an open network or Ctrl+C to cancel.
   The board accepts up to 32 bytes for the SSID and 64 bytes for the password.
   Update the firmware before using this version of the script. It checks for a fresh reply
   from the firmware before sending credentials, even with an explicit port or `--force`.
   Connect only the intended board on first use. After a successful transfer the script saves
   its reported chip ID in `.local/device-id` and refuses a different ID on subsequent runs.
   This guards against accidental port mix-ups. A device imitating the firmware could spoof the ID.
   To switch boards, move `.local/device-id` aside, create fresh logins and repeat step 3
   with `--force`. Check the port first.

   In separate mode the script sends Codex's account ID and refresh token. The board gets
   its own access token. The script rejects links to the default desktop login files.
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

Use `--only=codex` for Codex. Both `--only=codex` and `--only codex` work.
Keep the `--` separator after the npm script name so npm forwards the options.
The script accepts `--force` only with `--separate`. It rejects invalid provider names
and repeated options before reading credentials or opening the port.

## Switching login modes

A push without `--separate` replaces each included provider's login with a desktop access
token and removes its stored refresh token. The board then needs another push when that
token expires. Use `--only=codex` or `--only=claude` to leave the other provider untouched.
The same rule applies to launchd pushes and to logins sent alongside `--wifi`.

To switch back, disable the launchd job if installed, create fresh separate logins and
follow the re-login steps above. Switching modes does not make old refresh tokens reusable.

## Diagnostics

```sh
DEVICE_PORT=... npm run device:status          # clock, battery, tokens, last quotas
DEVICE_PORT=... npm run device:refresh-test    # refresh both providers
DEVICE_PORT=... npm run device:refresh-test -- codex  # refresh only Codex (or use claude)
DEVICE_PORT=... npm run device:diag            # usage HTTP status and token claims
```

Both `device:diag` and `device:refresh-test` can rotate refresh tokens. Each sends its command
once. If the reply is lost, check `device:status` before retrying. Failed requests return
a nonzero exit code. None of these commands print tokens or the Wi-Fi password.
See [HANDOFF.md](HANDOFF.md) for the design
notes, verified/unverified behaviour and known quirks.

## Project layout

- `firmware/src/main.cpp`: main firmware. `firmware/src/provisioning.h`: credential storage.
  `firmware/src/timing.h`: UTC conversion and retry intervals.
  `firmware/src/quotas.h`: validation of Codex and Claude usage responses.
  `firmware/src/jwt.h`: selected token claims for diagnostics only.
  `firmware/src/http_body.h`: limits decoded HTTP bodies to 64 KiB for successful
  responses and 4 KiB for errors, including transfers without `Content-Length`.
  `firmware/src/fonts/`: generated fonts (DejaVu
  Sans with diacritics). `firmware/src/icons.h`: Claude and OpenAI logos (Simple Icons, CC0).
- `firmware/scripts/ca_bundle.py`: builds the CA bundle (`firmware/generated/` is git-ignored).
- `scripts/`: USB provisioning and diagnostics.

The display text is in English.

## Local tests

After building the firmware, run these checks on macOS or Linux without a board.

```sh
python3 tests/test_provision_usb.py
for test in provisioning timing quotas http_body jwt; do
  c++ -std=c++17 -I firmware/.pio/libdeps/lilygo-t5-s3/ArduinoJson/src \
    "tests/test_$test.cpp" -o "firmware/.pio/test-$test" || exit 1
  "firmware/.pio/test-$test" || exit 1
done
```

## License

MIT, see [LICENSE](LICENSE).
