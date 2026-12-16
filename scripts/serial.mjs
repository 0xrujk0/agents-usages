// Shared USB-serial helpers (macOS and Linux). Windows is not supported by these scripts.
import {spawnSync} from 'node:child_process';
import {readdirSync} from 'node:fs';

export const PORT_HINT = process.platform === 'darwin' ? '/dev/cu.usbmodemXXXX' : '/dev/ttyACM0';

// Configure the port as raw 115200 8N1 without toggling DTR/RTS on close (BSD stty: -f, GNU stty: -F).
export function configurePort(port) {
  const flag = process.platform === 'darwin' ? '-f' : '-F';
  spawnSync('stty', [flag, port, '115200', 'raw', '-echo', '-hupcl']);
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
