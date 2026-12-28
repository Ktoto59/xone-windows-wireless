# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise installed state/query/stop tools without opening a physical adapter."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class RuntimeStateIntegrationTests(unittest.TestCase):
    def test_packaged_profiles_reject_capture_and_log_overrides(self):
        candidate = Path(os.environ.get('XONE_TEST_CANDIDATE', ROOT/'outputs/appliance-release'))
        radio = candidate/'xone-probe-cpp.exe'
        if not radio.exists():
            self.skipTest('Build-Appliance.cmd must complete first')
        caps = json.loads((candidate/'runtime-capabilities.json').read_text(encoding='utf-8'))
        if caps['DiagnosticJournal']:
            self.skipTest('Development build with explicit file diagnostics')
        self.assertFalse(caps['PacketTrace'])
        self.assertFalse(caps['AudioTrace'])
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            env = dict(os.environ, XONE_CPP_LOG_DIR=str(path/'journal'), XONE_CPP_TRACE='1', XONE_AUDIO_TRACE='1')
            help_text = subprocess.check_output([str(radio), '--help'], env=env, text=True)
            for flag in ('--capture', '--status-file', '--verbose'):
                self.assertNotIn(flag, help_text)
                # firmware-info only parses options and files. No radio is opened.
                run = subprocess.run([str(radio), 'firmware-info', flag, str(path/'output')], env=env,
                                     text=True, capture_output=True, timeout=10)
                self.assertEqual(run.returncode, 2)
                self.assertIn('Unknown option: ' + flag, run.stderr)
            self.assertEqual(list(path.iterdir()), [])
        for file in ('xone-probe-cpp.exe', 'xone-bind.exe', 'xone-background.exe'):
            payload = (candidate/file).read_bytes()
            for marker in ('XONE_CPP_LOG_DIR', 'XONE_CPP_TRACE', 'XONE_AUDIO_TRACE', 'native-crash-stack.txt',
                           'journal_stopping', 'Cannot write controller status', 'AUDIO RX WCID=', '.jsonl'):
                for encoding in ('utf-8', 'utf-16-le'):
                    self.assertNotIn(marker.encode(encoding), payload, f'{marker} in {file}')

    def test_query_and_stop_use_memory_despite_stale_files(self):
        candidate = Path(os.environ.get('XONE_TEST_CANDIDATE', ROOT/'outputs/appliance-release'))
        if not (candidate/'runtime-state-tests.exe').exists():
            self.skipTest('Build-Appliance.cmd must complete first')
        capabilities = json.loads((candidate/'runtime-capabilities.json').read_text(encoding='utf-8'))
        telemetry = capabilities['AudioTelemetryEnabled']
        self.assertEqual(capabilities['DefaultHeadsetReceiveMode'], 'low-latency')
        with tempfile.TemporaryDirectory(dir=ROOT/'work', prefix='memory-ipc-') as directory:
            root = Path(directory)
            output = root/'outputs'
            output.mkdir()
            (root/'work').mkdir()
            # Windows PowerShell 5.1 -File can evaluate parameter defaults before
            # PSScriptRoot is set. Exercise the installed layout without -Root.
            (root/'scripts').mkdir()
            for name in ('Setup-Helpers', 'Recovery-State', 'Stock-Driver', 'Setup-Lifecycle', 'Device-Config',
                         'Set-AudioSchedulingProfile', 'Get-AudioSchedulingStatus'):
                shutil.copy2(ROOT/'scripts'/f'{name}.ps1', root/'scripts')
            for name in ('xone-background.exe', 'runtime-capabilities.json'):
                shutil.copy2(candidate/name, output/name)
            stale = root/'work/maintenance-status.json'
            stale.write_text('{"Phase":"Stale","Process":{"Pid":0}}', encoding='utf-8')
            (root/'release-manifest.json').write_text(json.dumps({'Version': capabilities['Version']}), encoding='utf-8')
            profile_config = root/'config/devices.local.json'
            profile_config.parent.mkdir()
            profile_config.write_text('{"Version":1,"IdlePowerEnabled":false,"Devices":[]}', encoding='utf-8')
            script = root/'query.ps1'
            script.write_text('param($Helpers,$Root)\n. $Helpers\n'
                              'Read-XoneJson (Join-Path $Root "work/maintenance-status.json") | '
                              'ConvertTo-Json -Depth 8\n', encoding='utf-8-sig')
            powershell = Path(os.environ['SystemRoot'])/'System32/WindowsPowerShell/v1.0/powershell.exe'
            runner = [str(powershell), '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File']
            validate = [str(output/'xone-background.exe'), '--validate-config']
            config = json.loads(profile_config.read_text(encoding='utf-8'))
            subprocess.run(validate, check=True)
            for mode in ('low-latency', 'zero-copy', 'invalid', None):
                profile_config.write_text(json.dumps({**config, 'HeadsetUsbipReceiveMode': mode}), encoding='utf-8')
                self.assertEqual(subprocess.run(validate).returncode, 0 if mode in ('low-latency', 'zero-copy') else 1)
            profile_config.write_text(json.dumps(config), encoding='utf-8')
            for profile in ('P6', 'P3'):
                subprocess.run([*runner, str(root/'scripts/Set-AudioSchedulingProfile.ps1'),
                                '-Profile', profile], check=True, capture_output=True)
                self.assertEqual(json.loads(profile_config.read_text(encoding='utf-8')),
                                 {'Version': 1, 'IdlePowerEnabled': False, 'Devices': [], 'AudioProfile': profile})
            compare = root/'compare.ps1'
            compare.write_text(
                'param($Script,$Root,$Change)\n'
                "$ErrorActionPreference = 'Stop'\n"
                '$a = & $Script -Root $Root | ConvertFrom-Json\n'
                '$a.Delays.CoreToSession.Count = 6\n'
                '$a.Slots[0].Stats.RenderRephases = 1\n'
                'switch ($Change) {\n'
                '    RadioProcessChanged { $a.RadioPid += 1 }\n'
                '    AssociationChanged { $a.Slots[0].AssociationId += 1 }\n'
                '    GenerationChanged { $a.Slots[0].Generation += 1 }\n'
                '}\n'
                '& $Script -Root $Root -Previous $a\n', encoding='utf-8')
            before = {p.relative_to(root): p.stat().st_mtime_ns for p in root.rglob('*') if p.is_file()}
            server = subprocess.Popen([str(candidate/'runtime-state-tests.exe'), '--serve', str(root)],
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            try:
                self.assertEqual(server.stdout.readline().strip(), 'READY')
                state = json.loads(subprocess.check_output([str(output/'xone-background.exe'), '--status'], text=True))
                self.assertEqual(state['Host']['Phase'], 'Testing')
                self.assertEqual(state['Host']['Process']['Pid'], server.pid)
                self.assertGreaterEqual(state['ReadTickMs'], state['Radio']['AudioScheduling']['PublishedTickMs'])
                result = subprocess.check_output([*runner, str(script), str(ROOT/'scripts/Setup-Helpers.ps1'),
                                                  str(root)], text=True, encoding='utf-8')
                self.assertEqual(json.loads(result)['Phase'], 'Testing')
                snapshot_script = root/'scripts/Get-AudioSchedulingStatus.ps1'
                if not telemetry:
                    snapshot = json.loads(subprocess.check_output(
                        [*runner, str(snapshot_script)], text=True, encoding='utf-8'))
                    self.assertIs(snapshot['AudioTelemetryEnabled'], False)
                    self.assertEqual(snapshot['State'], 'Unavailable')
                    self.assertEqual(snapshot['Profile']['Applied'], 'P3')
                    self.assertEqual(snapshot['RequestedHeadsetReceiveMode'], 'low-latency')
                    for key in ('Delays', 'RadioTx', 'Slots', 'Rx'):
                        self.assertNotIn(key, snapshot)
                    self.assertNotIn('Delays', state['Radio']['AudioScheduling'])
                comparisons = ('Comparable', 'RadioProcessChanged', 'AssociationChanged', 'GenerationChanged') if telemetry else ()
                for expected in comparisons:
                    command = [*runner, str(compare), str(snapshot_script), str(root), expected]
                    compact = subprocess.check_output(command, text=True, encoding='utf-8')
                    self.assertNotIn('fixture-private', compact)
                    self.assertNotIn('fixture-mac', compact)
                    data = json.loads(compact)
                    self.assertEqual(data['Profile']['Applied'], 'P3')
                    self.assertEqual(data['RequestedHeadsetReceiveMode'], 'low-latency')
                    self.assertIs(data['AudioTelemetryEnabled'], True)
                    self.assertEqual(data['RuntimeVersion'], capabilities['Version'])
                    self.assertIsNotNone(data['RadioSnapshotAgeMs'])
                    stats = data['Slots'][0]['Stats']
                    for field in ('UsbImported', 'Ready', 'RadioConnected', 'RadioAssociated', 'RecoveryRequired'):
                        self.assertIs(stats[field], False)
                    self.assertIs(stats['AudioLayoutSupported'], True)
                    delta = data['Comparison']
                    if expected == 'RadioProcessChanged':
                        self.assertEqual(delta['State'], expected)
                        self.assertIsNone(delta['Delays'])
                    else:
                        self.assertEqual(delta['Slots'][0]['State'], expected)
                        self.assertEqual(delta['Delays']['CoreToSession']['Count'], 4)
                        self.assertNotIn('MaxUs', delta['Delays']['CoreToSession'])
                        self.assertNotIn('Over2ms', delta['Delays']['CoreToSession'])
                        if expected == "Comparable":
                            self.assertEqual(delta['Slots'][0]['Deltas']['Stats']['RenderRephases'], 1)
                subprocess.run([str(output/'xone-background.exe'), '--stop'], check=True, timeout=10)
                server.communicate(timeout=5)
                self.assertEqual(server.returncode, 0)
                self.assertEqual(json.loads(subprocess.check_output([str(output/'xone-background.exe'), '--status'], text=True)), {})
                after = {p.relative_to(root): p.stat().st_mtime_ns for p in root.rglob('*') if p.is_file()}
                self.assertEqual(before, after, 'Runtime query/stop wrote application files')
            finally:
                if server.poll() is None:
                    server.kill()
                    server.communicate(timeout=5)


if __name__ == '__main__':
    unittest.main()
