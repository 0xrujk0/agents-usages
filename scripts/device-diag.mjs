// Asks the LILYGO what the Codex usage endpoint answers to its stored credentials (no secrets printed).
// Sent once per invocation. Takes ~30 s (Wi-Fi + request).
//   DEVICE_PORT=<port> npm run device:diag
import {readOptions} from './cli.mjs';
import {requestDevice} from './serial.mjs';

readOptions('npm run device:diag');
const result = await requestDevice({cmd: 'diag'});

const when = t => t ? `${new Date(t * 1000).toLocaleString('sk-SK')} (${((t - result.now) / 3600).toFixed(1)} h)` : '-';
console.log(`\nWi-Fi: ${result.online ? 'ok' : 'NIE'}, hodiny: ${result.clock_ok ? 'ok' : 'NIE'}`);
const c = result.codex;
if (c?.retry_after_s) {
  console.error(`Codex rate limited. Wait at least ${c.retry_after_s} s before retrying.`);
  process.exitCode = 1;
}
if (!c) {
  console.error('Codex usage unavailable. Check Wi-Fi and the device clock.');
  process.exitCode = 1;
} else if (c.http === undefined) {
  console.error(`Codex usage skipped. Refresh: ${c.refresh_result ?? 'no access token'} (HTTP ${c.refresh_http || '-'}).`);
  process.exitCode = 1;
} else {
  console.log(`Codex usage: HTTP ${c.http}`);
  if (!(c.http >= 200 && c.http < 300)) process.exitCode = 1;
  const k = c.claims || {};
  console.log(`  token: issued ${when(k.iat)}, valid until ${when(k.exp)}`);
  console.log(`  plan in token: ${k.plan_claim ?? '-'}, client_id: ${k.client_id ?? '-'}, scp: ${JSON.stringify(k.scp ?? null)}`);
  console.log(`  ChatGPT-Account-Id: ${c.account_id_len} znakov`);
}
