// Triggers a real OAuth token refresh on the LILYGO and prints the outcome (no secrets).
// The device connects to Wi-Fi first, so this takes ~20-30 s. Send once per invocation.
//   DEVICE_PORT=<port> npm run device:refresh-test [-- codex|claude]
import {isProvider, usageError} from './cli.mjs';
import {requestDevice} from './serial.mjs';

const args = process.argv.slice(2);
if (args.length > 1 || (args.length === 1 && !isProvider(args[0]))) {
  usageError('npm run device:refresh-test [-- codex|claude]');
}
const provider = args[0] ?? 'both';
const result = await requestDevice({cmd: 'refresh-test', provider});

const inn = t => { if (!t) return 'unknown'; const s = t - result.now; return s < 0 ? 'already expired' : s < 7200 ? `in ${Math.round(s / 60)} min` : s < 172800 ? `in ${(s / 3600).toFixed(1)} h` : `in ${(s / 86400).toFixed(1)} d`; };
console.log(`\nWi-Fi: ${result.online ? 'connected' : 'NOT connected'}, clock: ${result.clock_ok ? 'ok' : 'not synced'}`);
const hint = {ok: 'refresh succeeded',
  storage_error: 'device storage write failed. The previous refresh token may no longer be valid. Check NVS before retrying.',
  rejected: 'server rejected the refresh token (400/401); log in again and use --force',
  rate_limited: 'rate limited. The board will wait before retrying.',
  failed: 'temporary error (403/5xx/network), retry next cycle',
  skipped_no_network_or_clock: 'HTTPS needs Wi-Fi and a synced clock'};
if (result.nvs_total) console.log(`NVS: ${result.nvs_used}/${result.nvs_total} entries used, ${result.nvs_free} free`);
for (const name of provider === 'both' ? ['codex', 'claude'] : [provider]) {
  const p = result.providers[name];
  if (!p) {
    console.error(`${name}: no refresh result`);
    process.exitCode = 1;
    continue;
  }
  // Older firmware can report a failed write alongside result "ok".
  const outcome = p.store_ok === false ? 'storage_error' : p.http === 429 ? 'rate_limited' : p.result;
  console.log(`${name}: ${outcome ?? 'unknown'}${p.http !== undefined ? ` (HTTP ${p.http || '-'})` : ''}${p.access_expires ? `, new access token valid ${inn(p.access_expires)}` : ''}\n  ${hint[outcome] ?? 'unexpected refresh result'}`);
  if (p.retry_after_s) console.log(`  Wait at least ${p.retry_after_s} s before retrying.`);
  if (outcome !== 'ok') process.exitCode = 1;
  if (outcome === 'ok') {
    const access = p.access_changed === undefined ? '' : `, access token ${p.access_changed ? 'new' : 'same'}`;
    console.log(`  storage write: ok${access}, refresh token ${p.refresh_changed ? 'new' : 'same'}`);
    const k = p.claims;
    if (k) console.log(`  issued ${k.iat ? new Date(k.iat * 1000).toLocaleString('en-GB') : '-'}, plan in token: ${k.plan_claim ?? '-'}`);
  }
}
