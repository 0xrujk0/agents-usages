// Installs a per-user launchd job that pushes fresh Claude/Codex access tokens to the
// LILYGO every 30 minutes (only when they changed). Remove with --uninstall.
import {writeFileSync, mkdirSync, existsSync, unlinkSync} from 'node:fs';
import {spawnSync} from 'node:child_process';
import {homedir} from 'node:os';
import {join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {readOptions} from './cli.mjs';

const {uninstall} = readOptions('node scripts/install-launchd.mjs [--uninstall]', {
  uninstall: {type: 'boolean'},
});
if (process.platform !== 'darwin') {
  console.error('The launchd provisioning job is available only on macOS.');
  process.exit(1);
}
const label = 'com.agents-usages.provision';
const agents = join(homedir(), 'Library/LaunchAgents');
const plist = join(agents, `${label}.plist`);
const domain = `gui/${process.getuid()}`;
const root = fileURLToPath(new URL('..', import.meta.url));

function launchctl(...args) {
  const result = spawnSync('launchctl', args, {encoding: 'utf8', timeout: 15000});
  if (result.error || result.signal) {
    console.error('Could not run launchctl:', result.error?.message ?? result.signal);
    process.exit(1);
  }
  return result;
}

function stopIfLoaded() {
  const service = `${domain}/${label}`;
  if (launchctl('print', service).status !== 0) return;
  const result = launchctl('bootout', service);
  if (result.status !== 0) {
    console.error('Could not stop the provisioning job:', result.stderr.trim());
    process.exit(1);
  }
}

if (uninstall) {
  stopIfLoaded();
  if (existsSync(plist)) unlinkSync(plist);
  console.log('Removed.');
  process.exit(0);
}
const port = process.env.DEVICE_PORT;
if (!port) { console.error('Set DEVICE_PORT=<port> (the LILYGO port).'); process.exit(1); }
stopIfLoaded();
mkdirSync(agents, {recursive: true});
mkdirSync(join(root, '.local'), {recursive: true, mode: 0o700});
const esc = s => s.replace(/&/g, '&amp;').replace(/</g, '&lt;');
writeFileSync(plist, `<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>${label}</string>
  <key>ProgramArguments</key><array>
    <string>${esc(process.execPath)}</string>
    <string>${esc(join(root, 'scripts/provision-device.mjs'))}</string>
    <string>--if-changed</string>
  </array>
  <key>EnvironmentVariables</key><dict><key>DEVICE_PORT</key><string>${esc(port)}</string></dict>
  <key>StartInterval</key><integer>1800</integer>
  <key>RunAtLoad</key><true/>
  <key>StandardOutPath</key><string>${esc(join(root, '.local/provision.log'))}</string>
  <key>StandardErrorPath</key><string>${esc(join(root, '.local/provision.log'))}</string>
</dict></plist>
`, {mode: 0o600});
const r = launchctl('bootstrap', domain, plist);
if (r.status !== 0) { console.error('launchctl failed:', r.stderr.trim()); process.exit(1); }
console.log(`Installed ${label}: runs every 30 min, log in .local/provision.log`);
