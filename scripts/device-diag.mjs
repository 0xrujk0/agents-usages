// Asks the LILYGO what the Codex usage endpoint answers to its stored credentials (no secrets printed).
// Sent ONCE per connection; takes ~30 s (Wi-Fi + request).
//   DEVICE_PORT=<port> npm run device:diag
import {spawn} from 'node:child_process';
import {existsSync, openSync, writeSync, closeSync} from 'node:fs';
import {readOptions} from './cli.mjs';
import {configurePort, requirePort} from './serial.mjs';

readOptions('npm run device:diag');
const port = requirePort();
console.log(`Waiting for ${port} (up to 11 min; press RST on the board to speed this up)...`);
const deadline = Date.now() + 11 * 60 * 1000;
let result = null;
while (!result && Date.now() < deadline) {
  if (!existsSync(port)) { await new Promise(r => setTimeout(r, 200)); continue; }
  configurePort(port);
  const reader = spawn('cat', [port], {stdio: ['ignore', 'pipe', 'ignore']});
  let buffer = '';
  reader.stdout.on('data', d => { buffer += d; });
  await new Promise(r => setTimeout(r, 800));
  try { const fd = openSync(port, 'w'); try { writeSync(fd, '{"cmd":"diag"}\n'); } finally { closeSync(fd); } } catch {}
  console.log('Command sent, waiting for the device...');
  for (let i = 0; i < 150 && !result && existsSync(port); i++) {
    await new Promise(r => setTimeout(r, 400));
    const m = buffer.match(/DIAG (\{.*\})\r?\n/);
    if (m) { try { result = JSON.parse(m[1]); } catch {} }
  }
  reader.kill();
}
if (!result) { console.error('No answer from device.'); process.exit(1); }
const when = t => t ? `${new Date(t * 1000).toLocaleString('sk-SK')} (${((t - result.now) / 3600).toFixed(1)} h)` : '-';
console.log(`\nWi-Fi: ${result.online ? 'ok' : 'NIE'}, hodiny: ${result.clock_ok ? 'ok' : 'NIE'}`);
const c = result.codex;
if (c?.retry_after_s) {
  console.error(`Codex rate limited. Wait at least ${c.retry_after_s} s before retrying.`);
  process.exitCode = 1;
}
if (c && c.http === undefined) {
  console.error(`Codex usage skipped. Refresh: ${c.refresh_result ?? 'no access token'} (HTTP ${c.refresh_http || '-'}).`);
  process.exitCode = 1;
} else if (c) {
  console.log(`Codex usage: HTTP ${c.http}${c.error ? `\n  server response: ${c.error}` : ''}`);
  const k = c.claims || {};
  console.log(`  token: issued ${when(k.iat)}, valid until ${when(k.exp)}`);
  console.log(`  plan in token: ${k.plan_claim ?? '-'}, client_id: ${k.client_id ?? '-'}, scp: ${JSON.stringify(k.scp ?? null)}`);
  console.log(`  ChatGPT-Account-Id: ${c.account_id_len} znakov`);
}
