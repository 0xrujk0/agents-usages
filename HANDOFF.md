# Design notes: LILYGO Codex / Claude quota display

The LILYGO T5 4.7 S3 board (revision V2.4) reads the 5 h and 7 d quotas for Codex and Claude
**directly over home Wi-Fi**. The firmware runs on the board.

## Verified / unverified

Verified:
- The firmware builds and flashes (`pio run`, data hash is verified).
- The board fetched real Codex and Claude quotas from a home network. Codex works from a
  residential IP; the HTTP 403 seen earlier was caused by Cloudflare egress IPs.
- Separate logins (`~/.codex-lilygo`, `~/.claude-lilygo`) were pushed; the board holds both
  access and refresh tokens.
- Codex token refresh: `device:refresh-test` returned HTTP 200 and `device:diag` showed usage
  HTTP 200 with a fresh token (plan `prolite`).

Unverified:
- Claude refresh (`refresh-test claude`) has not been run. The Claude token did renew by itself
  according to `device:status`.
- The display layout was designed from font metrics. 100 % (three digits) and the error state
  have not been tried on the board.

## Files

- `firmware/src/main.cpp`: main firmware. `firmware/src/provisioning.h`: credential storage.
  `firmware/src/fonts/`: generated fonts.
  `firmware/src/icons.h`: Claude and OpenAI logos as bitmaps.
  `firmware/platformio.ini`, `firmware/scripts/ca_bundle.py`.
- `scripts/provision-device.mjs`: Wi-Fi and tokens to NVS over USB.
  `scripts/device-status.mjs`, `scripts/device-refresh-test.mjs`, `scripts/device-diag.mjs`:
  diagnostics. `scripts/install-launchd.mjs`: job for the non-`--separate` mode (do not use
  it with a separate login).
- npm scripts: `firmware:build`, `firmware:flash`, `provision:device` (`--only=codex|claude`),
  `device:status`, `device:refresh-test`, `device:diag`.

## Things to know

- **Port:** the board shows up as `/dev/cu.usbmodemXXXX` (ESP32-S3, `303A:1001`). If another
  `cu.usbmodem*` device (e.g. a USB audio interface) is attached, never flash to it. Pass the
  port via `DEVICE_PORT` / `--upload-port`.
- **USB exists only while the board is awake.** After each cycle it deep-sleeps (10 min; 30 min
  after a 429 or an expired login) and the port disappears. After waking it listens for 15 s.
  The scripts wait for the port; `RST` wakes the board immediately. To flash: wait for a wake-up,
  or enter the bootloader: hold `STR_IO0`, press `RST`, release `STR_IO0` (buttons are on the
  back, top left of the SD card slot; BOOT is labelled `STR_IO0`).
- **Separate login:** the board owns its refresh token and rotates it. The copies in the
  `-lilygo` directories on the Mac become invalid after the first rotation: do not use them.
  On "login expired": log in again in the `-lilygo` directories and run
  `npm run provision:device -- --separate --force`.
- **In separate mode the Codex access token is not stored.** The JWT is several kB, and NVS writes eventually fail
  because the small partition (630 entries) gets fragmented. The board derives an access token
  from the refresh token at the start of each cycle and keeps it in RAM; only the small rotated
  refresh token goes to NVS. The original bug: the server rejected an old pre-upgrade token
  (`token_expired`) and writing the new one silently failed. The Claude token is small and is stored.
- **Plans and windows:** Codex `plan_type` (e.g. `prolite`: weekly limit only, `secondary_window`
  is null) is stored and shown; if a plan lacks one window, a single large block is drawn.
  Claude: a null window or `resets_at: null` means 0 % (previously caused `invalid_payload`).
- **Token refresh endpoints:** Codex `https://auth.openai.com/oauth/token` (client
  `app_EMoamEEZ73f0CkXaXp7hrann`), Claude `https://platform.claude.com/v1/oauth/token` (client
  `9d1c250a-e61b-44d9-88ed-5944d1962f5e`); both observed in the installed Codex 0.167.1 and
  Claude Code 2.1.311 binaries. They are internal and unofficial: re-verify after any change.
  The new refresh token is written to NVS first.
- **Refresh logic:** proactive before expiry (Claude `expires_in`, Codex `exp` in the JWT) and
  after a 401. A rejected refresh token (400/401) marks the provider as "login expired" until
  new logins are pushed. 403/429/5xx are retried next cycle.
- **Security:** tokens are in NVS without flash encryption. `status` and `refresh-test` never
  print tokens or the Wi-Fi password.
- **Charging** is only estimated (the board has no status pin): a connected USB host (SOF frames)
  or a voltage rise between cycles. A dumb power adapter is detected only by the voltage rise.
- **Other:** the USB RX buffer must be 16 kB (`Serial.setRxBufferSize`), otherwise lines
  containing tokens are truncated. The grey frame around the display does not come from the code
  (it is not redrawn after a reset).

## Possible next steps

- Run `device:refresh-test claude` and check the state after the first real Claude refresh.
- Consider shortening the 15 s USB window when no host is detected (battery saving).
