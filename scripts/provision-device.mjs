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
//   DEVICE_PORT=<port> npm run provision:device
//   npm run provision:device -- --if-changed  # for launchd: send only when a token changed
import {spawnSync} from 'node:child_process';
import {readFileSync, writeFileSync, existsSync, mkdirSync, statSync} from 'node:fs';
import {fileURLToPath} from 'node:url';
import {homedir} from 'node:os';
import {resolve, join} from 'node:path';
import {once} from 'node:events';
import {createInterface} from 'node:readline';
import {Writable} from 'node:stream';
import {createHash, randomBytes, scryptSync, timingSafeEqual} from 'node:crypto';
import {isProvider, readOptions, usageError} from './cli.mjs';
import {findPort, provisionPort, waitForPort} from './serial.mjs';

function fail(message) { console.error(message); process.exit(1); }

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
    if (t?.account_id && (separate ? t.refresh_token : t.access_token)) return t;
  } catch {}
  console.warn('Codex login unavailable. Skipping Codex.');
  return null;
}

const usage = 'npm run provision:device -- [--separate [--force]] [--only=codex|claude] [--wifi] [--if-changed]';
const {separate, force, only, wifi, 'if-changed': ifChanged} = readOptions(usage, {
  separate: {type: 'boolean'},
  force: {type: 'boolean'},
  only: {type: 'string'},
  wifi: {type: 'boolean'},
  'if-changed': {type: 'boolean'},
});
if (only !== undefined && !isProvider(only)) usageError(usage);
if (force && !separate) usageError(usage);

// A directory alias or a linked credentials file can still point at the main login.
function sameFile(a, b) {
  if (resolve(a) === resolve(b)) return true;
  const left = statSync(a, {throwIfNoEntry: false, bigint: true});
  const right = statSync(b, {throwIfNoEntry: false, bigint: true});
  return left && right && left.dev === right.dev && left.ino === right.ino;
}

if (separate) {
  process.env.CLAUDE_CONFIG_DIR ||= join(homedir(), '.claude-lilygo');
  process.env.CODEX_HOME ||= join(homedir(), '.codex-lilygo');
  for (const [provider, dir, file] of [['claude', process.env.CLAUDE_CONFIG_DIR, '.credentials.json'],
                                      ['codex', process.env.CODEX_HOME, 'auth.json']]) {
    if (only && provider !== only) continue;
    const main = join(homedir(), '.' + provider);
    if (sameFile(dir, main) || sameFile(join(dir, file), join(main, file))) {
      fail('--separate must not use your main login directories (they would be rotated away).');
    }
  }
}
const separateMarker = fileURLToPath(new URL('../.local/separate-pushed', import.meta.url));
if (separate && existsSync(separateMarker) && !force)
  fail('The device already owns its own login. Pushing the original refresh tokens again would invalidate them.\n' +
       'Create fresh logins in the -lilygo directories and rerun with --force.');

const message = {cmd: 'provision'};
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
  message.codex_account = codex.account_id;
  if (separate) message.codex_refresh = codex.refresh_token;
  else message.codex_token = codex.access_token;
}

async function readWifi() {
  let ssid, pass;
  // Keep readline's terminal editing, but suppress its output from the first
  // password character, even when both lines arrive in a single paste.
  const output = new Writable({
    write(chunk, encoding, done) {
      if (ssid === undefined) process.stdout.write(chunk);
      done();
    },
  });
  const rl = createInterface({input: process.stdin, output, terminal: !!process.stdin.isTTY, historySize: 0});
  rl.on('SIGINT', () => rl.close());
  rl.on('line', line => {
    if (ssid === undefined) {
      ssid = line.trim();
      if (!ssid) return rl.close();
      process.stdout.write('Wi-Fi password: ');
    } else {
      pass = line;
      rl.close();
    }
  });
  process.stdout.write('Wi-Fi SSID: ');
  try {
    await once(rl, 'close');
  } finally {
    rl.close();
    console.log();
  }
  if (ssid === '') fail('SSID required.');
  if (pass === undefined) fail('Wi-Fi setup cancelled.');
  if (Buffer.byteLength(ssid) > 32 || Buffer.byteLength(pass) > 64) {
    fail('Wi-Fi SSID exceeds 32 bytes or password exceeds 64 bytes.');
  }
  return {ssid, pass};
}
if ((only || separate) && !codex && !claude) fail('No matching login available. No settings sent.');
if (wifi) Object.assign(message, await readWifi());
if (Object.keys(message).length === 1) fail('Nothing to send.');

// The acknowledged payload can include a Wi-Fi password. Only compare versioned
// scrypt records. Replace legacy or malformed state after the next device ACK.
const stateDir = fileURLToPath(new URL('../.local/', import.meta.url));
const stateFile = stateDir + 'pushed-digest';
const previous = ifChanged && existsSync(stateFile)
  ? /^scrypt-v1:([a-f0-9]{32}):([a-f0-9]{64})$/.exec(readFileSync(stateFile, 'utf8'))
  : null;
const salt = previous ? Buffer.from(previous[1], 'hex') : randomBytes(16);
const digest = scryptSync(JSON.stringify(message), salt, 32, {
  N: 2 ** 17, r: 8, p: 1, maxmem: 192 * 1024 * 1024,
});
if (previous && timingSafeEqual(digest, Buffer.from(previous[2], 'hex'))) {
  console.log('Tokens unchanged since last push; nothing to do.');
  process.exit(0);
}

const deviceFile = join(stateDir, 'device-id');
let port;
try {
  port = await waitForPort(findPort());
} catch (error) {
  fail(error.message);
}
let expectedId = null;
try {
  expectedId = readFileSync(deviceFile, 'utf8').trim();
} catch (error) {
  if (error.code !== 'ENOENT') fail('Cannot read .local/device-id. No credentials sent.');
}
let deviceId;
try {
  deviceId = await provisionPort(port, message, expectedId);
} catch (error) {
  fail(error.message);
}
mkdirSync(stateDir, {recursive: true, mode: 0o700});
if (expectedId === null) writeFileSync(deviceFile, deviceId + '\n', {mode: 0o600, flag: 'wx'});
writeFileSync(stateFile, `scrypt-v1:${salt.toString('hex')}:${digest.toString('hex')}`, {mode: 0o600});
if (separate) writeFileSync(separateMarker, new Date().toISOString() + '\n', {mode: 0o600});
console.log('Device provisioned:', Object.keys(message).filter(k => k !== 'cmd' && k !== 'pass' && !/token|refresh/.test(k)).join(', ') + (separate ? ' [own login incl. refresh tokens]' : '') +
  (message.pass !== undefined ? ', pass' : ''));
