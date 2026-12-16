// Run on the Mac with the LILYGO connected over USB. Sends Wi-Fi settings and tokens
// over serial into the device's NVS. Secrets stay in memory; nothing is printed.
// Default mode sends access tokens only (they expire; rerun or schedule it).
// --separate mode gives the device its OWN login (refresh tokens included) so it can
// renew itself: log in once with CLAUDE_CONFIG_DIR=~/.claude-lilygo and
// CODEX_HOME=~/.codex-lilygo, push once, and never use those logins again (the device
// rotates the refresh tokens; a stale copy would be rejected). Usage:
//   npm run provision:device -- --separate --wifi
// Add --only=codex (or claude) to replace just one provider's login, e.g. after re-logging in.
//   npm run provision:device            # tokens only (Wi-Fi kept on device)
//   npm run provision:device -- --wifi  # also asks for Wi-Fi SSID/password
//   DEVICE_PORT=/dev/cu.usbmodemXXXX npm run provision:device
//   npm run provision:device -- --if-changed  # for launchd: send only when a token changed
import {spawnSync, spawn} from 'node:child_process';
import {readFileSync, writeFileSync, existsSync, readdirSync, openSync, writeSync, closeSync, mkdirSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {homedir} from 'node:os';
import {resolve, join} from 'node:path';
import {createInterface} from 'node:readline/promises';
import {createHash} from 'node:crypto';

function fail(message) { console.error(message); process.exit(1); }

function findPort() {
  if (process.env.DEVICE_PORT) return process.env.DEVICE_PORT;
  const ports = readdirSync('/dev').filter(n => /^cu\.usbmodem/.test(n)).map(n => '/dev/' + n);
  if (ports.length !== 1) fail(`Expected exactly one /dev/cu.usbmodem* port, found ${ports.length}. Set DEVICE_PORT.`);
  return ports[0];
}

function claudeToken() {
  const defaultDir = join(homedir(), '.claude');
  const configDir = resolve(process.env.CLAUDE_CONFIG_DIR || defaultDir);
  let raw;
  if (process.platform === 'darwin') {
    const suffix = configDir === defaultDir ? '' : '-' + createHash('sha256').update(configDir).digest('hex').slice(0, 8);
    const r = spawnSync('/usr/bin/security', ['find-generic-password', '-s', `Claude Code-credentials${suffix}`, '-w'],
      {encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'], timeout: 60000});
    if (!r.error && r.status === 0) raw = r.stdout;
  }
  const file = join(configDir, '.credentials.json');
  if (!raw && existsSync(file)) raw = readFileSync(file, 'utf8');
  try {
    const oauth = JSON.parse(raw).claudeAiOauth;
    if (separate) return oauth?.accessToken && oauth?.refreshToken ? oauth : null;
    if (typeof oauth?.expiresAt === 'number' && oauth.expiresAt <= Date.now()) {
      console.warn('Claude access token expired: open Claude Code once, then rerun. Skipping Claude.');
      return null;
    }
    return oauth?.accessToken ? {accessToken: oauth.accessToken} : null;
  } catch { console.warn('Claude login unavailable. Skipping Claude.'); return null; }
}

function codexTokens() {
  try {
    const t = JSON.parse(readFileSync(join(process.env.CODEX_HOME || join(homedir(), '.codex'), 'auth.json'), 'utf8')).tokens;
    if (t?.access_token && t?.account_id && (!separate || t?.refresh_token)) return t;
  } catch {}
  console.warn('Codex login unavailable. Skipping Codex.');
  return null;
}

const separate = process.argv.includes('--separate');
if (separate) {
  process.env.CLAUDE_CONFIG_DIR ||= join(homedir(), '.claude-lilygo');
  process.env.CODEX_HOME ||= join(homedir(), '.codex-lilygo');
  const shared = [[process.env.CLAUDE_CONFIG_DIR, '.claude'], [process.env.CODEX_HOME, '.codex']]
    .filter(([dir, name]) => resolve(dir) === join(homedir(), name));
  if (shared.length) fail('--separate must not use your main login directories (they would be rotated away).');
}
const separateMarker = fileURLToPath(new URL('../.local/separate-pushed', import.meta.url));
if (separate && existsSync(separateMarker) && !process.argv.includes('--force'))
  fail('The device already owns its own login. Pushing the original refresh tokens again would invalidate them.\n' +
       'Create fresh logins in the -lilygo directories and rerun with --force.');

const message = {cmd: 'provision'};
const only = (process.argv.find(a => a.startsWith('--only=')) || '').slice(7);   // codex | claude
const claude = only === 'codex' ? null : claudeToken();
if (claude) {
  message.claude_token = claude.accessToken;
  if (separate) {
    message.claude_refresh = claude.refreshToken;
    if (typeof claude.expiresAt === 'number') message.claude_exp = Math.floor(claude.expiresAt / 1000);
  }
}
const codex = only === 'claude' ? null : codexTokens();
if (codex) {
  message.codex_token = codex.access_token; message.codex_account = codex.account_id;
  if (separate) message.codex_refresh = codex.refresh_token;
}

if (process.argv.includes('--wifi')) {
  const rl = createInterface({input: process.stdin, output: process.stdout});
  message.ssid = (await rl.question('Wi-Fi SSID: ')).trim();
  // Password is echoed by readline; run in a private terminal.
  message.pass = await rl.question('Wi-Fi password: ');
  rl.close();
  if (!message.ssid) fail('SSID required.');
}
if (Object.keys(message).length === 1) fail('Nothing to send.');

// Remember a digest of what the device last acknowledged (the digest is not reversible
// into a token) so scheduled runs stay silent while Claude/Codex keep the same tokens.
const stateDir = fileURLToPath(new URL('../.local/', import.meta.url));
const stateFile = stateDir + 'pushed-digest';
const digest = createHash('sha256').update(JSON.stringify(message)).digest('hex');
if (process.argv.includes('--if-changed') && existsSync(stateFile) && readFileSync(stateFile, 'utf8') === digest) {
  console.log('Tokens unchanged since last push; nothing to do.');
  process.exit(0);
}

const port = findPort();
const line = JSON.stringify(message) + '\n';
// The USB port exists only while the device is awake (it vanishes in deep sleep and
// the device listens for ~15 s after each wake-up, every 10 min). Wait for it, then
// resend until acknowledged. Press RST to wake it immediately.
console.log(`Waiting for ${port} (up to 11 min; press RST on the board to speed this up)...`);
const deadline = Date.now() + 11 * 60 * 1000;
let ok = false;
while (!ok && Date.now() < deadline) {
  if (!existsSync(port)) { await new Promise(r => setTimeout(r, 200)); continue; }
  spawnSync('stty', ['-f', port, '115200', 'raw', '-echo', '-hupcl']);
  const reader = spawn('cat', [port], {stdio: ['ignore', 'pipe', 'ignore']});
  let reply = '';
  reader.stdout.on('data', d => { reply += d; });
  for (let i = 0; i < 30 && !ok && existsSync(port); i++) {
    try { const fd = openSync(port, 'w'); try { writeSync(fd, line); } finally { closeSync(fd); } } catch {}
    await new Promise(r => setTimeout(r, 400));
    ok = /OK provisioned/.test(reply);
  }
  reader.kill();
}
if (!ok) fail('No acknowledgement from device. Check the cable/port and retry.');
mkdirSync(stateDir, {recursive: true, mode: 0o700});
writeFileSync(stateFile, digest, {mode: 0o600});
if (separate) writeFileSync(separateMarker, new Date().toISOString() + '\n', {mode: 0o600});
console.log('Device provisioned:', Object.keys(message).filter(k => k !== 'cmd' && k !== 'pass' && !/token|refresh/.test(k)).join(', ') + (separate ? ' [own login incl. refresh tokens]' : '') +
  (message.pass !== undefined ? ', pass' : ''));
