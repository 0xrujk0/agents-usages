"""USB provisioning integration tests. Run with python3 tests/test_provision_usb.py."""
import json
import os
from pathlib import Path
import plistlib
import select
import shutil
import subprocess
import sys
import tempfile
import termios
import unittest


class ProvisionUSB(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.state = self.root / '.local'
        shutil.copytree(Path(__file__).resolve().parents[1] / 'scripts', self.root / 'scripts')
        (self.root / 'auth.json').write_text(json.dumps({'tokens': {
            'access_token': 'test-access', 'account_id': 'test-id', 'refresh_token': 'test-refresh',
        }}))
        self.master, self.slave = os.openpty()
        self.addCleanup(os.close, self.slave)
        self.addCleanup(self.disconnect)
        self.env = dict(os.environ, HOME=str(self.root), DEVICE_PORT=os.ttyname(self.slave), CODEX_HOME=str(self.root),
                        CLAUDE_CONFIG_DIR=str(self.root))
        self.node = subprocess.check_output(['node', '-p', 'process.execPath'], text=True).strip()

    def disconnect(self):
        if self.master is not None:
            os.close(self.master)
            self.master = None

    def start(self, script='provision-device', args=('--only=codex', '--separate', '--force')):
        self.proc = subprocess.Popen(
            [self.node, f'scripts/{script}.mjs', *args],
            cwd=self.root, env=self.env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.addCleanup(self.proc.wait)
        self.addCleanup(self.proc.kill)

    def receive(self):
        data = b''
        while not data.endswith(b'\n'):
            self.assertTrue(select.select([self.master], [], [], 3)[0], 'No USB frame')
            data += os.read(self.master, 4096)
        return json.loads(data)

    def probe(self):
        self.start()
        hello = self.receive()
        self.assertEqual(set(hello), {'cmd', 'nonce'})
        self.assertEqual(hello['cmd'], 'hello')
        self.assertRegex(hello['nonce'], '^[0-9a-f]{32}$')
        return hello['nonce']

    def identify(self, nonce):
        os.write(self.master, f'HELLO agents-usages/lilygo-t5-s3/1 {nonce} 123456abcdef\r\n'.encode())

    def finish(self, success=False):
        out, err = self.proc.communicate(timeout=8)
        self.assertEqual(self.proc.returncode, 0 if success else 1, out + err)
        self.assertNotIn('test-refresh', out + err)
        for file in ('pushed-digest', 'separate-pushed'):
            self.assertEqual((self.state / file).exists(), success)
        while self.master is not None and select.select([self.master], [], [], 0)[0]:
            self.assertNotIn(b'provision', os.read(self.master, 4096))
        return err

    def test_invalid_args_stop_before_usb_or_launchd(self):
        cases = {
            'provision-device': [
                ['--separate', '--force', '--only=cluade'], ['--only='], ['--only'],
                ['--only=codex', '--only', 'claude'], ['--only', '--force'],
                ['--seperate'], ['--wifi=false'], ['--force'], ['claude'],
            ],
            'device-refresh-test': [['cluade'], [''], ['codex', 'claude'], ['--only=codex']],
            'device-status': [['unexpected']],
            'device-diag': [['--typo']],
            'install-launchd': [['--uninstal'], ['--uninstall', 'extra']],
        }
        env = dict(self.env, HOME=str(self.root), PATH=str(self.root))
        for script, examples in cases.items():
            for args in examples:
                with self.subTest(script=script, args=args):
                    result = subprocess.run(
                        [self.node, f'scripts/{script}.mjs', *args], cwd=self.root, env=env,
                        capture_output=True, text=True, timeout=3, stdin=subprocess.DEVNULL)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertIn('Usage:', result.stderr)
                    self.assertEqual(result.stdout, '')
                    self.assertFalse(self.state.exists())
                    self.assertFalse(select.select([self.master], [], [], 0)[0])

    def test_refresh_provider_selection(self):
        for args, provider in [((), 'both'), (('codex',), 'codex'), (('claude',), 'claude')]:
            with self.subTest(provider=provider):
                self.start('device-refresh-test', args)
                self.assertEqual(self.receive(), {'cmd': 'refresh-test', 'provider': provider})
                names = ('codex', 'claude') if provider == 'both' else (provider,)
                reply = {'providers': {name: {'result': 'ok'} for name in names}}
                os.write(self.master, f'REFRESH {json.dumps(reply)}\r\n'.encode())
                out, err = self.proc.communicate(timeout=3)
                self.assertEqual(self.proc.returncode, 0, out + err)

    def test_launchd_in_temporary_home(self):
        executable = self.root / 'launchctl'
        executable.write_text('#!/bin/sh\necho "$1" >> calls\n'
                              'if [ "$1" = bootout ]; then exit "${STOP_STATUS:-0}"; fi\n')
        executable.chmod(0o700)
        env = dict(self.env, PATH=str(self.root))

        def run(*args):
            return subprocess.run([self.node, 'scripts/install-launchd.mjs', *args],
                                  cwd=self.root, env=env, text=True, capture_output=True, timeout=3)

        result = run()
        calls = self.root / 'calls'
        if sys.platform != 'darwin':
            self.assertEqual(result.returncode, 1)
            self.assertIn('macOS', result.stderr)
            self.assertFalse(calls.exists())
            return
        self.assertEqual(result.returncode, 0, result.stderr)
        plist = self.root / 'Library/LaunchAgents/com.agents-usages.provision.plist'
        job = plistlib.loads(plist.read_bytes())
        self.assertEqual(job['EnvironmentVariables']['DEVICE_PORT'], self.env['DEVICE_PORT'])
        self.assertEqual(job['ProgramArguments'][-1], '--if-changed')
        self.assertEqual(calls.read_text().splitlines(), ['print', 'bootout', 'bootstrap'])
        env['STOP_STATUS'] = '1'
        self.assertEqual(run('--uninstall').returncode, 1)
        self.assertTrue(plist.exists())
        env['STOP_STATUS'] = '0'
        self.assertEqual(run('--uninstall').returncode, 0)
        self.assertFalse(plist.exists())

    def test_missing_requested_login_does_not_mark_wifi_as_separate(self):
        self.env['CODEX_HOME'] = str(self.root / 'missing')
        self.start(args=('--only=codex', '--separate', '--wifi'))
        self.assertIn('No matching login', self.finish())
        self.assertFalse(self.state.exists())

    def test_bad_reply_does_not_repeat_refresh_or_leak_data(self):
        self.start('device-refresh-test', ('codex',))
        self.assertEqual(self.receive()['cmd'], 'refresh-test')
        os.write(self.master, b'REFRESH {test-refresh}\n')
        self.assertIn('Invalid USB response', self.finish())

    def test_diagnostics_bound_incomplete_lines(self):
        self.start('device-diag', ())
        self.assertEqual(self.receive()['cmd'], 'diag')
        os.write(self.master, b'DIAG ' + b'x' * 8192)
        self.assertIn('Unexpected USB response', self.finish())

    def test_diagnostics_report_failure_without_server_body(self):
        self.start('device-diag', ())
        self.receive()
        os.write(self.master, b'DIAG {"codex":{"http":401,"error":"test-refresh"}}\n')
        self.finish()

    def test_refresh_rejection_is_a_failure(self):
        self.start('device-refresh-test', ('codex',))
        self.receive()
        os.write(self.master, b'REFRESH {"providers":{"codex":{"result":"rejected"}}}\n')
        self.finish()

    def test_offline_status_without_clock(self):
        self.start('device-status', ())
        self.assertEqual(self.receive(), {'cmd': 'status'})
        payload = {'clock_ok': False, 'now': 0, 'last_cycle': 0, 'last_wait_s': 600,
                   'last_rssi': 0, 'free_heap': 65536, 'battery_mv': 3700, 'providers': {}}
        os.write(self.master, f'STATUS {json.dumps(payload)}\r\n'.encode())
        out, err = self.proc.communicate(timeout=3)
        self.assertEqual(self.proc.returncode, 0, err)
        self.assertIn('Last cycle: time unknown', out)
        self.assertIn('sleep interval 10 min', out)
        self.assertIn('offline', out)

    def test_rate_limit_diagnostics(self):
        limited = {'http': 429, 'result': 'rate_limited', 'retry_after_s': 3600}
        cases = [
            ('device-refresh-test', 'REFRESH', {'providers': {'codex': limited}}),
            ('device-diag', 'DIAG', {'codex': {'refresh_http': 429, 'refresh_result': 'rate_limited',
                                               'retry_after_s': 3600}}),
        ]
        for script, prefix, payload in cases:
            with self.subTest(script=script):
                self.start(script, ())
                self.receive()
                os.write(self.master, f'{prefix} {json.dumps(payload)}\r\n'.encode())
                out, err = self.proc.communicate(timeout=3)
                self.assertEqual(self.proc.returncode, 1, out + err)
                self.assertIn('3600 s', out + err)
                self.assertNotIn('undefined', out + err)

    def test_confirmed_transfer(self):
        nonce = self.probe()
        os.write(self.master, b'OK provisioned\r\n')  # stale ACK
        self.identify(nonce)
        self.assertEqual(self.receive(), {'cmd': 'provision', 'codex_account': 'test-id',
                                          'codex_refresh': 'test-refresh'})
        os.write(self.master, b'OK provisioned\r\n')
        self.finish(True)
        self.assertEqual((self.state / 'device-id').read_text().strip(), '123456abcdef')

    def test_separate_rejects_aliases_of_main_login(self):
        main = self.root / '.codex'
        main.mkdir()
        (main / 'auth.json').write_text((self.root / 'auth.json').read_text())
        alias = self.root / 'alias'
        alias.symlink_to(main, target_is_directory=True)
        linked = self.root / 'linked'
        linked.mkdir()
        (linked / 'auth.json').symlink_to(main / 'auth.json')
        for directory in (main, alias, linked):
            with self.subTest(directory=directory):
                self.env['CODEX_HOME'] = str(directory)
                self.start()
                self.assertIn('main login', self.finish())
                self.assertFalse(select.select([self.master], [], [], 0)[0])

    def wifi_prompt(self, keys, success):
        terminal, slave = os.openpty()
        self.addCleanup(os.close, terminal)
        self.addCleanup(os.close, slave)
        before = termios.tcgetattr(slave)
        self.proc = subprocess.Popen(
            [self.node, 'scripts/provision-device.mjs', '--only=codex', '--wifi'],
            cwd=self.root, env=self.env, stdin=slave, stdout=slave, stderr=subprocess.PIPE)
        self.addCleanup(self.proc.wait)
        self.addCleanup(self.proc.kill)
        output = b''
        while b'Wi-Fi SSID: ' not in output:
            self.assertTrue(select.select([terminal], [], [], 3)[0])
            output += os.read(terminal, 4096)
        os.write(terminal, b'Network\r' + keys)
        # Drain the terminal while Node restores its original terminal mode.
        while b'\n' not in output.partition(b'Wi-Fi password: ')[2]:
            self.assertTrue(select.select([terminal], [], [], 3)[0], output)
            output += os.read(terminal, 4096)
        if success:
            self.identify(self.receive()['nonce'])
            frame = self.receive()
            self.assertEqual(frame['codex_token'], 'test-access')
            self.assertNotIn('codex_refresh', frame)
            self.assertEqual(frame['ssid'], 'Network')
            self.assertEqual(frame['pass'], keys[:-1].decode())
            os.write(self.master, b'OK provisioned\r\n')
        _, err = self.proc.communicate(timeout=3)
        while select.select([terminal], [], [], 0)[0]:
            output += os.read(terminal, 4096)
        self.assertIn(b'Wi-Fi password: ', output)
        self.assertNotIn(b'test-secret', output + err)
        self.assertEqual(self.proc.returncode, 0 if success else 1, err)
        self.assertEqual(termios.tcgetattr(slave), before)
        self.assertFalse(select.select([self.master], [], [], 0)[0])

    def test_wifi_hidden_password(self):
        self.wifi_prompt(b' test-secret \r', True)
        record = self.state / 'pushed-digest'
        first = record.read_text()
        self.assertRegex(first, r'^scrypt-v1:[0-9a-f]{32}:[0-9a-f]{64}$')
        self.wifi_prompt(b' test-secret \r', True)
        self.assertNotEqual(first.split(':')[1], record.read_text().split(':')[1])

    def test_if_changed_migrates_after_ack_and_detects_token_changes(self):
        self.state.mkdir()
        record = self.state / 'pushed-digest'
        legacy = 'a' * 64
        record.write_text(legacy)
        args = ('--only=codex', '--if-changed')

        def send(token, previous):
            self.start(args=args)
            self.identify(self.receive()['nonce'])
            self.assertEqual(self.receive()['codex_token'], token)
            self.assertEqual(record.read_text(), previous)
            os.write(self.master, b'OK provisioned\r\n')
            _, err = self.proc.communicate(timeout=5)
            self.assertEqual(self.proc.returncode, 0, err)
            self.assertNotEqual(record.read_text(), previous)

        send('test-access', legacy)
        saved = record.read_text()
        self.start(args=args)
        out, err = self.proc.communicate(timeout=5)
        self.assertEqual(self.proc.returncode, 0, err)
        self.assertIn('Tokens unchanged', out)
        self.assertFalse(select.select([self.master], [], [], 0)[0])
        auth = self.root / 'auth.json'
        auth.write_text(auth.read_text().replace('test-access', 'updated-access'))
        send('updated-access', saved)

    def test_wifi_open_network(self):
        self.wifi_prompt(b'\r', True)

    def test_wifi_cancel(self):
        self.wifi_prompt(b'test-secret\x03', False)

    def test_stale_nonce_and_echo(self):
        nonce = self.probe()
        self.identify('0' * 32)
        os.write(self.master, (json.dumps({'cmd': 'hello', 'nonce': nonce}) + '\n').encode())
        self.assertEqual(self.receive()['cmd'], 'hello')
        os.write(self.master, b'ERR cmd\r\n')
        self.assertIn('outdated firmware', self.finish())

    def test_different_board_even_with_force(self):
        self.state.mkdir()
        (self.state / 'device-id').write_text('111111111111\n')
        self.identify(self.probe())
        self.assertIn('Different board', self.finish())

    def test_port_path_changed_during_verification(self):
        alias = self.root / 'port'
        alias.symlink_to(os.ttyname(self.slave))
        self.env['DEVICE_PORT'] = str(alias)
        nonce = self.probe()
        other, slave = os.openpty()
        self.addCleanup(os.close, other)
        self.addCleanup(os.close, slave)
        alias.unlink()
        alias.symlink_to(os.ttyname(slave))
        self.identify(nonce)
        self.assertEqual(self.receive()['cmd'], 'provision')
        os.write(self.master, b'OK provisioned\r\n')
        self.finish(True)
        self.assertFalse(select.select([other], [], [], 0)[0])

    def test_disconnect_before_ack(self):
        self.identify(self.probe())
        self.assertEqual(self.receive()['cmd'], 'provision')
        self.disconnect()
        self.finish()
        self.assertFalse((self.state / 'device-id').exists())

    def test_failed_configuration(self):
        self.env['PATH'] = str(self.root)
        self.start()
        self.assertIn('stty', self.finish())
        self.assertFalse(select.select([self.master], [], [], 0)[0])

    def test_regular_file(self):
        target = self.root / 'file'
        target.write_text('unchanged')
        self.env['DEVICE_PORT'] = str(target)
        self.start()
        self.assertIn('serial terminal', self.finish())
        self.assertEqual(target.read_text(), 'unchanged')

    def test_storage_error(self):
        self.identify(self.probe())
        self.assertEqual(self.receive()['cmd'], 'provision')
        os.write(self.master, b'ERR storage\r\n')
        self.assertIn('storage error', self.finish())
        self.assertFalse((self.state / 'device-id').exists())

    def test_missing_ack_does_not_replay(self):
        self.identify(self.probe())
        self.assertEqual(self.receive()['cmd'], 'provision')
        self.assertIn('No acknowledgement', self.finish())


if __name__ == '__main__':
    unittest.main()
