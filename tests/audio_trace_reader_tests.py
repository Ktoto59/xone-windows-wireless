# SPDX-License-Identifier: GPL-2.0-or-later
"""Real cross-process numeric IPC; no USB, installed runtime, configuration or pairing."""
import ctypes
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT/'outputs/audio-trace'

@unittest.skipUnless(os.name == 'nt' and (BIN/'fixture.exe').exists(), 'Build Test-AudioTrace.cmd first')
class AudioTraceReaderTests(unittest.TestCase):
    def test_cross_process_clock_bounded_window_and_privacy(self):
        with tempfile.TemporaryDirectory(dir=ROOT/'work', prefix='trace-ipc-') as private:
            fixture = subprocess.Popen([str(BIN/'fixture.exe'), private], stdin=subprocess.PIPE,
                                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            try:
                self.assertEqual(fixture.stdout.readline().strip(), 'ready')
                ticks = ctypes.c_longlong()
                self.assertTrue(ctypes.windll.kernel32.QueryPerformanceCounter(ctypes.byref(ticks)))
                time.sleep(0.02)  # observer only; let the explicitly requested post-window elapse
                raw = subprocess.check_output([str(BIN/'xone-audio-trace.exe'), '--root', private,
                                               '--marker-qpc', str(ticks.value), '--before', '3', '--after', '0'], text=True)
                result = json.loads(raw)
                self.assertTrue(result['ProviderAlive'] and result['PostWindowElapsed'])
                self.assertTrue(result['Complete'])
                self.assertTrue(result['OrderAnalysis'])
                self.assertEqual(result['OrderAnalysis'][0]['ConfirmedDiscardedUnique'], 0)
                self.assertEqual(result['OrderAnalysis'][0]['ReceiveOrder']['Reordered'], 0)
                self.assertEqual(result['MarkerQpc'], ticks.value)
                self.assertTrue(result['Events'])
                for event in result['Events']:
                    self.assertLessEqual(result['FromNs'], event['AtNs'])
                    self.assertLessEqual(event['AtNs'], result['ToNs'])
                    self.assertEqual((event['Stream'],event['Generation'],event['Import']), (101,2,3))
                lane = result['Lanes'][0]
                self.assertEqual(lane['Overwritten'], 9000-8192)
                self.assertEqual(lane['ReadMisses'], 0)
                self.assertTrue(lane['CoversStart'])
                clock = result['Clock']
                predicted = (clock['SteadyBeforeNs']+clock['SteadyAfterNs'])//2 + round(
                    (ticks.value-clock['Qpc'])*1e9/clock['Frequency'])
                self.assertLessEqual(abs(predicted-result['MarkerNs']), 2)
                for forbidden in ['Mac', 'Address', 'Payload', 'Key', 'Serial', 'Path']:
                    self.assertNotIn('"'+forbidden+'"', raw)
                self.assertNotIn(private, raw)
                too_old = json.loads(subprocess.check_output([str(BIN/'xone-audio-trace.exe'), '--root', private,
                                                             '--marker-qpc', str(ticks.value), '--before', '8', '--after', '0'], text=True))
                self.assertFalse(too_old['Lanes'][0]['CoversStart'])
                self.assertFalse(too_old['Complete'])
            finally:
                fixture.communicate('\n', timeout=10)
                self.assertEqual(fixture.returncode, 0)

    def test_unavailable_does_not_fabricate_zero(self):
        with tempfile.TemporaryDirectory(dir=ROOT/'work', prefix='trace-absent-') as private:
            result = subprocess.run([str(BIN/'xone-audio-trace.exe'), '--root', private], capture_output=True, text=True)
            self.assertEqual(result.returncode, 2)
            self.assertEqual(result.stdout, '')
            self.assertIn('unavailable', result.stderr)

if __name__ == '__main__':
    unittest.main()
