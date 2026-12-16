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
const label = 'com.agents-usages.provision';
const plist = join(homedir(), 'Library/LaunchAgents', `${label}.plist`);
const domain = `gui/${process.getuid()}`;
const root = fileURLToPath(new URL('..', import.meta.url));

if (uninstall) {
  spawnSync('launchctl', ['bootout', `${domain}/${label}`], {stdio: 'ignore'});
  if (existsSync(plist)) unlinkSync(plist);
  console.log('Removed.');
  process.exit(0);
}
const port = process.env.DEVICE_PORT;
if (!port) { console.error('Set DEVICE_PORT=<port> (the LILYGO port).'); process.exit(1); }
mkdirSync(join(root, '.local'), {recursive: true});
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
`);
spawnSync('launchctl', ['bootout', `${domain}/${label}`], {stdio: 'ignore'});
const r = spawnSync('launchctl', ['bootstrap', domain, plist], {encoding: 'utf8'});
if (r.status !== 0) { console.error('launchctl failed:', r.stderr.trim()); process.exit(1); }
console.log(`Installed ${label}: runs every 30 min, log in .local/provision.log`);
