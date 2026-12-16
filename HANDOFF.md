# LILYGO T5 firmware notes

See the [README](README.md) for setup, diagnostics and login recovery.

## Checks on real hardware

- [ ] Confirm that `npm run device:status` responds after the latest flash.
      The write hashes matched, but the post-reboot USB check received no reply.
- [ ] Verify Claude token rotation with `npm run device:refresh-test -- claude`
      and check the next usage reading. This command rotates live credentials.
- [ ] Check that the display fits three-digit percentages and error labels.

## Storage and refresh

With `--separate`, the board stores both providers' refresh tokens in NVS.
It writes a rotated refresh token first so a later write failure cannot lose it.

- **Codex** obtains a fresh access token each online cycle and keeps it in RAM.
  Repeatedly writing the multi-kilobyte JWT can fail as NVS fragments.
- **Claude** stores the smaller access token and its expiry in NVS. It refreshes
  when the token is missing, within 15 minutes of expiry or after a usage HTTP 401.

## Firmware constraints

- **USB** needs a 16 KiB receive buffer for provisioning frames up to 8 KiB.
  The default 256-byte buffer can truncate credentials.
- **Quota parsing** accepts a single supported window for Codex. Claude must
  supply both keys, though either window can be null. Validate both windows
  before replacing a provider's cached reading.
- **Retry timing** is shared across diagnostics, refresh and usage for each
  provider. HTTP 429 blocks that provider for the rest of the wake cycle.
  The longer of the two providers' delays determines sleep time.
- **Charging** is an estimate based on USB host activity or a voltage rise
  between wakes. The board has no charge-status pin.
