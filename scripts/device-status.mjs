// Asks the LILYGO for its status over USB serial and prints a readable summary.
// The device never reports tokens or Wi-Fi credentials. The USB port exists only while the
// device is awake, so this waits for it (press RST to wake it immediately).
//   DEVICE_PORT=<port> npm run device:status
import {readOptions} from './cli.mjs';
import {requestDevice} from './serial.mjs';

readOptions('npm run device:status');
const status = await requestDevice({cmd: 'status'});

const ago = t => { if (!t) return 'never'; const s = (status.now || Date.now() / 1000) - t; return s < 0 ? 'in the future' : s < 120 ? `${Math.round(s)} s ago` : s < 7200 ? `${Math.round(s / 60)} min ago` : `${(s / 3600).toFixed(1)} h ago`; };
const inn = t => { if (!t) return 'unknown'; const s = t - (status.now || Date.now() / 1000); return s < 0 ? `expired ${ago(t)}` : s < 7200 ? `in ${Math.round(s / 60)} min` : s < 172800 ? `in ${(s / 3600).toFixed(1)} h` : `in ${(s / 86400).toFixed(1)} d`; };
const clock = t => t ? new Date(t * 1000).toLocaleString('sk-SK') : '-';

console.log(`\nClock: ${status.clock_ok ? clock(status.now) : 'not synced'}`);
const lastCycle = status.last_cycle ? ago(status.last_cycle) : status.last_wait_s ? 'time unknown' : 'never';
const sleep = status.last_wait_s ? `, sleep interval ${Math.round(status.last_wait_s / 60)} min` : '';
console.log(`Last cycle: ${lastCycle}${sleep}, Wi-Fi RSSI ${status.last_rssi || 'offline'}`);
if (status.nvs_total) console.log(`NVS: ${status.nvs_used}/${status.nvs_total} entries`);
console.log(`Battery: ${status.battery_mv >= 2500 ? status.battery_mv + ' mV' : 'not connected (USB)'}${status.charging ? ', charging' : ''}, free heap ${Math.round(status.free_heap / 1024)} kB`);
for (const [name, p] of Object.entries(status.providers)) {
  console.log(`\n${name}: ${p.last_status}`);
  console.log(`  quotas: 5 h ${p.pct_5h < 0 ? '-' : p.pct_5h + ' %'}, 7 d ${p.pct_7d < 0 ? '-' : p.pct_7d + ' %'} (measured ${ago(p.updated)})`);
  if (name === 'codex' && p.has_refresh_token && !p.has_access_token) console.log('  access token: not stored (derived from the refresh token at the start of each cycle)');
  else console.log(`  access token: ${p.has_access_token ? 'present' : 'missing'}, expires ${inn(p.access_expires)}${p.access_rejected ? ', REJECTED' : ''}`);
  console.log(`  refresh token: ${p.has_refresh_token ? 'present' : 'missing'}${p.refresh_rejected ? ', REJECTED (log in again)' : ''}`);
}
