// Shared USB-serial helpers (macOS and Linux). Windows is not supported by these scripts.
import {spawnSync} from 'node:child_process';
import {randomBytes} from 'node:crypto';
import {closeSync, constants, openSync, readSync, readdirSync, writeSync} from 'node:fs';
import {setTimeout as delay} from 'node:timers/promises';
import {isatty} from 'node:tty';

export const PORT_HINT = process.platform === 'darwin' ? '/dev/cu.usbmodemXXXX' : '/dev/ttyACM0';

// Configure the port as raw 115200 8N1 without toggling DTR/RTS on close (BSD stty: -f, GNU stty: -F).
export function configurePort(port, fd) {
  const flag = process.platform === 'darwin' ? '-f' : '-F';
  const args = ['115200', 'raw', '-echo', '-hupcl'];
  if (fd === undefined) args.unshift(flag, port);
  else args.push('min', '0', 'time', '1'); // bound reads even if the driver ignores O_NONBLOCK
  const result = spawnSync('stty', args, {stdio: [fd ?? 'ignore', 'ignore', 'pipe'], timeout: 3000});
  if (result.error || result.status !== 0) throw new Error(`Could not configure ${port} with stty.`);
}

async function writeFrame(fd, frame, deadline) {
  let offset = 0;
  while (offset < frame.length) {
    if (performance.now() >= deadline) throw new Error('USB write timed out.');
    try {
      const n = writeSync(fd, frame, offset, frame.length - offset);
      if (!n) throw new Error('USB disconnected during write.');
      offset += n;
    } catch (error) {
      if (error.code !== 'EAGAIN') throw error;
      await delay(20);
    }
  }
}

// Only the public probe can be repeated. Never replay a credential write after a lost reply.
async function waitForReply(fd, pattern, probe) {
  const deadline = performance.now() + 5000;
  const buffer = Buffer.alloc(512);
  let nextProbe = 0;
  let pending = '';
  while (performance.now() < deadline) {
    if (probe && performance.now() >= nextProbe) {
      await writeFrame(fd, probe, deadline);
      nextProbe = performance.now() + 500;
    }
    let n = 0;
    try { n = readSync(fd, buffer, 0, buffer.length, null); }
    catch (error) { if (error.code !== 'EAGAIN') throw error; }
    if (!n) { await delay(25); continue; }
    const lines = (pending + buffer.toString('latin1', 0, n)).split('\n');
    pending = lines.pop();
    if (pending.length > 1024) throw new Error('Unexpected USB response.');
    for (const raw of lines) {
      const line = raw.replace(/\r$/, '');
      const match = line.match(pattern);
      if (match) return match;
      if (probe && line === 'ERR cmd') throw new Error('Unknown device or outdated firmware. Check the port and firmware version.');
      if (!probe && line === 'ERR storage') throw new Error('Device storage error. Some settings may have been saved. Check NVS with npm run device:status before retrying.');
      if (!probe && line.startsWith('ERR ')) throw new Error('Device rejected provisioning.');
    }
  }
  throw new Error(probe ? 'Device verification failed. Check the port and firmware version.'
    : 'No acknowledgement. Check device status before retrying.');
}

export async function provisionPort(port, message, expectedId) {
  const frame = Buffer.from(JSON.stringify(message) + '\n');
  if (frame.length - 1 > 8192) throw new Error('Provisioning message exceeds the firmware line limit.');
  // Keep the same open device through configuration, verification, and transfer.
  const fd = openSync(port, constants.O_RDWR | constants.O_NOCTTY | constants.O_NONBLOCK);
  try {
    if (!isatty(fd)) throw new Error(`${port} is not a serial terminal.`);
    configurePort(port, fd);
    const nonce = randomBytes(16).toString('hex');
    const probe = Buffer.from(JSON.stringify({cmd: 'hello', nonce}) + '\n');
    const pattern = new RegExp(`^HELLO agents-usages/lilygo-t5-s3/1 ${nonce} ([0-9a-f]{12})$`);
    const [, id] = await waitForReply(fd, pattern, probe);
    if (expectedId !== null && expectedId !== id) {
      throw new Error('Different board than the one in .local/device-id. No credentials sent.');
    }
    await writeFrame(fd, frame, performance.now() + 5000);
    await waitForReply(fd, /^OK provisioned$/);
    return id;
  } finally {
    closeSync(fd);
  }
}

export function requirePort() {
  const port = process.env.DEVICE_PORT;
  if (!port) { console.error(`Set DEVICE_PORT=${PORT_HINT} (the LILYGO port).`); process.exit(1); }
  return port;
}

// DEVICE_PORT, else the only USB CDC port present (not an option for audio interfaces: set DEVICE_PORT then).
export function findPort() {
  if (process.env.DEVICE_PORT) return process.env.DEVICE_PORT;
  const re = process.platform === 'darwin' ? /^cu\.usbmodem/ : /^ttyACM/;
  const ports = readdirSync('/dev').filter(n => re.test(n)).map(n => '/dev/' + n);
  if (ports.length !== 1) {
    console.error(`Expected exactly one ${PORT_HINT.replace(/X+$|0$/, '*')} port, found ${ports.length}. Set DEVICE_PORT.`);
    process.exit(1);
  }
  return ports[0];
}
