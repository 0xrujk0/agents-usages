// Shared USB-serial helpers (macOS and Linux). Windows is not supported by these scripts.
import {spawnSync} from 'node:child_process';
import {randomBytes} from 'node:crypto';
import {closeSync, constants, existsSync, openSync, readSync, readdirSync, writeSync} from 'node:fs';
import {setTimeout as delay} from 'node:timers/promises';
import {isatty} from 'node:tty';

export const PORT_HINT = process.platform === 'darwin' ? '/dev/cu.usbmodemXXXX' : '/dev/ttyACM0';

export async function waitForPort(port) {
  console.log(`Waiting for ${port} (up to 11 min; press RST on the board to speed this up)...`);
  const deadline = performance.now() + 11 * 60 * 1000;
  while (!existsSync(port)) {
    if (performance.now() >= deadline) throw new Error('USB port did not appear. Check the cable and port.');
    await delay(200);
  }
  return port;
}

// Configure the open descriptor, including a read timeout for drivers that ignore O_NONBLOCK.
async function withPort(port, run) {
  const fd = openSync(port, constants.O_RDWR | constants.O_NOCTTY | constants.O_NONBLOCK);
  try {
    if (!isatty(fd)) throw new Error(`${port} is not a serial terminal.`);
    const args = ['115200', 'raw', '-echo', '-hupcl', 'min', '0', 'time', '1'];
    const result = spawnSync('stty', args, {stdio: [fd, 'ignore', 'pipe'], timeout: 3000});
    if (result.error || result.status !== 0) throw new Error(`Could not configure ${port} with stty.`);
    return await run(fd);
  } finally {
    closeSync(fd);
  }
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

// Only hello and status are safe to repeat. Keep partial UTF-8 lines as bytes.
async function waitForReply(fd, pattern, {probe, timeout = 5000, maxLine = 1024} = {}) {
  const deadline = performance.now() + timeout;
  const buffer = Buffer.alloc(512);
  let nextProbe = 0;
  let pending = Buffer.alloc(0);
  while (performance.now() < deadline) {
    if (probe && performance.now() >= nextProbe) {
      await writeFrame(fd, probe, deadline);
      nextProbe = performance.now() + 500;
    }
    let n = 0;
    try { n = readSync(fd, buffer, 0, buffer.length, null); }
    catch (error) { if (error.code !== 'EAGAIN') throw error; }
    if (!n) { await delay(25); continue; }
    pending = Buffer.concat([pending, buffer.subarray(0, n)]);
    let end;
    while ((end = pending.indexOf(10)) !== -1) {
      if (end > maxLine) throw new Error('Unexpected USB response.');
      const line = pending.toString('utf8', 0, end).replace(/\r$/, '');
      pending = pending.subarray(end + 1);
      const match = line.match(pattern);
      if (match) return match;
      if (line === 'ERR cmd') throw new Error('Unknown device or outdated firmware. Check the port and firmware version.');
      if (line === 'ERR credentials') throw new Error('Invalid credentials. No settings were changed.');
      if (line === 'ERR storage') throw new Error('Device storage error. Some settings may have been saved. Check NVS with npm run device:status before retrying.');
      if (line.startsWith('ERR ')) throw new Error('Device rejected the command.');
    }
    if (pending.length > maxLine) throw new Error('Unexpected USB response.');
  }
  return null;
}

export async function provisionPort(port, message, expectedId) {
  const frame = Buffer.from(JSON.stringify(message) + '\n');
  if (frame.length - 1 > 8192) throw new Error('Provisioning message exceeds the firmware line limit.');
  return withPort(port, async fd => {
    const nonce = randomBytes(16).toString('hex');
    const probe = Buffer.from(JSON.stringify({cmd: 'hello', nonce}) + '\n');
    const pattern = new RegExp(`^HELLO agents-usages/lilygo-t5-s3/1 ${nonce} ([0-9a-f]{12})$`);
    const match = await waitForReply(fd, pattern, {probe});
    if (!match) throw new Error('Device verification failed. Check the port and firmware version.');
    const [, id] = match;
    if (expectedId !== null && expectedId !== id) {
      throw new Error('Different board than the one in .local/device-id. No credentials sent.');
    }
    await writeFrame(fd, frame, performance.now() + 5000);
    if (!await waitForReply(fd, /^OK provisioned$/)) {
      throw new Error('No acknowledgement. Check device status before retrying.');
    }
    return id;
  });
}

// Both diag and refresh-test can rotate credentials. After sending either,
// a timeout or disconnect is an unknown outcome, never a reason to resend.
export async function requestDevice(message) {
  const status = message.cmd === 'status';
  const prefix = {status: 'STATUS', diag: 'DIAG', 'refresh-test': 'REFRESH'}[message.cmd];
  const frame = Buffer.from(JSON.stringify(message) + '\n');
  try {
    const port = await waitForPort(requirePort());
    return await withPort(port, async fd => {
      if (!status) {
        await delay(800); // allow a newly enumerated board to start listening
        await writeFrame(fd, frame, performance.now() + 5000);
        console.log('Command sent, waiting for the device...');
      }
      const match = await waitForReply(fd, new RegExp(`^${prefix} (.+)$`), {
        probe: status ? frame : undefined, timeout: status ? 12000 : 60000, maxLine: 8192,
      });
      if (!match) throw new Error('No answer from device.');
      // Avoid exposing the raw reply in a JSON syntax error.
      let data;
      try { data = JSON.parse(match[1]); } catch { throw new Error('Invalid USB response.'); }
      if (!data || typeof data !== 'object' || Array.isArray(data) ||
          (message.cmd !== 'diag' && !data.providers)) throw new Error('Invalid USB response.');
      return data;
    });
  } catch (error) {
    console.error(error.message);
    if (!status) console.error('Check device status before retrying.');
    process.exit(1);
  }
}

function requirePort() {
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
