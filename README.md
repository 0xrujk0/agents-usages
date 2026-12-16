<h1 align="center">
  <img src="docs/images/agents-usages.svg" alt="agents-usages" width="376">
</h1>

<p align="center">
  <strong>Codex and Claude limits on e-ink.</strong><br>
  See what's left and when it resets, even with your laptop closed.
</p>

<p align="center">
  <a href="#quick-start">Setup</a> ·
  <a href="#diagnostics">Diagnostics</a> ·
  <a href="#troubleshooting">Help</a> ·
  <a href="#development">Development</a>
</p>

![A white LILYGO T5 on a wooden desk showing Codex weekly usage alongside Claude five-hour and weekly usage](docs/images/lilygo-quotas.jpg)

**13% used, 87% left, two minutes to reset.** That's the five-hour Claude window
in the photo. Codex reports only a weekly limit here, so it gets one large readout.

The LILYGO T5 fetches usage over Wi-Fi, updates the screen and usually sleeps
for **10 minutes**. The image stays visible. With dedicated logins, the board
renews its own tokens and runs without a server.

## Quick start

| You'll need | Details |
| --- | --- |
| Hardware | LILYGO T5 4.7″ S3, revision V2.4, a USB data cable and Wi-Fi |
| Build tools | [PlatformIO](https://platformio.org/) (`pio`), Node.js 22+ and npm |
| Accounts | Codex CLI, Claude Code or both |

> [!WARNING]
> The board stores credentials in **unencrypted flash**. Anyone with physical access
> could read them. Use a board you control and create dedicated sessions in step 2.
> This project is independent of OpenAI and Anthropic. Both unofficial endpoints can change.

<details>
<summary><strong>macOS, Linux and Windows support</strong></summary>

- **macOS** is the tested setup. The script looks for Claude credentials in Keychain,
  then in `$CLAUDE_CONFIG_DIR/.credentials.json`.
- **Linux** support is untested. Install `stty` and grant your user access to the
  serial port, typically through the `dialout` group. Claude credentials come from
  `$CLAUDE_CONFIG_DIR/.credentials.json`.
- **Windows** can build and flash with PlatformIO. The npm build commands use POSIX
  shell syntax, so run `pio run -d firmware` and
  `pio run -d firmware -t upload --upload-port COM3` directly, using your own COM
  port. For USB provisioning and diagnostics, attach the board to WSL using
  `usbipd` and follow the Linux steps.

</details>

### 1. Flash the board

Connect the board, then run these commands from the repository root.

```sh
npm run firmware:build
pio device list
```

Find the ESP32-S3 USB ID **`303A:1001`**. Use its port below and keep this
terminal open for the remaining steps. On Linux, expect a path like `/dev/ttyACM0`.

```sh
export DEVICE_PORT=/dev/cu.usbmodemXXXX  # replace with your port
npm run firmware:flash -- --upload-port "$DEVICE_PORT"
```

> [!TIP]
> The USB port disappears during deep sleep. Press **RST** to wake the board.
> To keep it ready for flashing, hold **STR_IO0**, press **RST**, then release
> **STR_IO0**. Check the port again before flashing.

### 2. Sign in for the board

Use your existing accounts, but create a **new session** for each provider
in a dedicated directory. This keeps token rotation separate from your desktop CLI.

**Codex**

```sh
CODEX_HOME="$HOME/.codex-lilygo" codex login
```

**Claude** · Run `/login` in Claude Code, then exit.

```sh
CLAUDE_CONFIG_DIR="$HOME/.claude-lilygo" claude
```

### 3. Send Wi-Fi settings and logins

```sh
npm run provision:device -- --separate --wifi
```

For one provider, append `--only=codex` or `--only=claude`. The password prompt
hides input. Press Enter for an open network or Ctrl+C to cancel. The SSID can
be up to 32 bytes and the password up to 64 bytes.

After **Device provisioned**, leave the board powered on. It waits 15 seconds
for more USB commands, connects to Wi-Fi, syncs its clock and draws the first
readings. Look for **current** beside each provider.

> [!IMPORTANT]
> Once the board starts rotating tokens, the copies in the `-lilygo` directories
> can become invalid. Leave those sessions to the board. Avoid running
> `provision:install` in this mode because it replaces them with desktop logins.

<details>
<summary><strong>How USB verification works and how to switch boards</strong></summary>

Connect only the intended board on first use. The script checks a fresh challenge
response before sending credentials and saves the reported chip ID in
`.local/device-id` after acknowledgement.

Later transfers must match that ID, even with an explicit port or `--force`.
This catches accidental port mix-ups. A device imitating the firmware could
still spoof the ID.

To change boards, check the new port, move `.local/device-id` aside, create
fresh logins and repeat step 3 with `--force`. Without `DEVICE_PORT`, provisioning
can select a port automatically when exactly one matching USB serial port exists.

</details>

## Diagnostics

Start with the read-only status command. It reports usage, battery voltage,
clock, Wi-Fi signal, storage use and login state.

```sh
npm run device:status
```

The scripts use the `DEVICE_PORT` from step 1 and wait up to 11 minutes for
it to appear. Press **RST** to wake the board. It listens for 15 seconds.

| Command | What it does |
| --- | --- |
| `npm run device:diag` | Shows the Codex HTTP status and selected token claims. |
| `npm run device:refresh-test -- codex` | Refreshes the Codex login. |
| `npm run device:refresh-test -- claude` | Refreshes the Claude login. |
| `npm run device:refresh-test` | Refreshes both logins. |

Both `diag` and `refresh-test` can **rotate real tokens**. Each sends its command
once. If the reply is lost, check `device:status` before retrying. Failed requests
return a nonzero exit code. The scripts keep tokens and the Wi-Fi password out of
the output.

## Troubleshooting

| On the display | What to do |
| --- | --- |
| **login expired** | [Sign in again](#renew-a-login) for the affected provider. |
| **rate limited** | Give the board at least 30 minutes. A provider can extend the wait to six hours. |
| **offline** or **last known** | Check Wi-Fi and the measurement time. The board hides countdowns until its clock is reliable. |
| **unexpected response** | The board kept the previous reading. If this persists, check whether the provider changed its response format. |
| **storage error** | Check NVS usage with `npm run device:status` before attempting another refresh. |

The display uses English labels and Bratislava local time. If a known reset
passes while the board is offline, the expired percentage disappears on the
next screen update.

### Renew a login

Create a fresh session and send **only the affected provider**. The other
provider and Wi-Fi settings stay intact.

**Codex**

```sh
CODEX_HOME="$HOME/.codex-lilygo" codex login
npm run provision:device -- --separate --only=codex --force
```

**Claude** · Run `/login`, then exit before the second command.

```sh
CLAUDE_CONFIG_DIR="$HOME/.claude-lilygo" claude
npm run provision:device -- --separate --only=claude --force
```

Keep the `--` separator so npm forwards the options. A repeat transfer requires
`--force`, which is valid only with `--separate`. It cannot revive a rotated token.

<details>
<summary><strong>Alternative setup with desktop-managed tokens and macOS launchd</strong></summary>

A transfer without `--separate` sends desktop access tokens and **removes the
stored refresh token** for each included provider. This also applies when you
add `--wifi`. Use `--only=codex` or `--only=claude` to update just one provider.

```sh
npm run provision:device -- --wifi  # first setup
npm run provision:device            # resend access tokens, keep Wi-Fi
```

In this mode, the computer must send fresh access tokens when the old ones
expire. On macOS, the optional launchd job checks every 30 minutes and sends
tokens over USB only when they change.

```sh
npm run provision:install
```

To return to independent operation, run `npm run provision:uninstall` first,
then [renew the board's logins](#renew-a-login).

</details>

## Development

After the first firmware build, run the host tests on macOS or Linux with
Python 3, Node.js and a C++17 compiler. The tests use PlatformIO's ArduinoJson
headers, simulated USB devices and temporary files. You can leave the board unplugged.

```sh
npm test
```

<details>
<summary><strong>Source map</strong></summary>

| Area | Files |
| --- | --- |
| Wake cycle, display and deep sleep | [main.cpp](firmware/src/main.cpp) |
| Quota parsing and retry intervals | [quotas.h](firmware/src/quotas.h) · [timing.h](firmware/src/timing.h) |
| Credential storage and diagnostic claims | [provisioning.h](firmware/src/provisioning.h) · [jwt.h](firmware/src/jwt.h) |
| HTTP body limits and TLS roots | [http_body.h](firmware/src/http_body.h) · [ca_bundle.py](firmware/scripts/ca_bundle.py) |
| USB commands and macOS automation | [scripts](scripts/) · [tests](tests/) |
| DejaVu Sans and Simple Icons (CC0) | [fonts](firmware/src/fonts/) · [icons.h](firmware/src/icons.h) |

</details>

[Hardware notes and verification history](HANDOFF.md) · [MIT license](LICENSE)
