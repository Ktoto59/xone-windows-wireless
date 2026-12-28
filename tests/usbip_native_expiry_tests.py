# SPDX-License-Identifier: GPL-2.0-or-later
"""A final expired render must reach the TCP peer even if all input stops."""
import os
import struct
import time
from unittest.mock import patch

from usbip_native_transport_tests import ROOT, NativeTransportCase, exact, submit


class NativeExpiryTests(NativeTransportCase):
    def test_last_native_rejection_wakes_replies(self):
        probe = ROOT/'outputs/usbip-native-expiry-probe.exe'
        with patch.dict(os.environ, XONE_TEST_USBIP_PROBE=str(probe)):
            self.start('0b32')
        sock = self.connect(0x8003)
        self.assertEqual(exact(sock, 320)[:8], bytes.fromhex('0111000300000000'))
        for seq, setup in [(1, '0009010000000000'), (2, '010b010001000000')]:
            sock.sendall(submit(seq, 0, 0, setup=bytes.fromhex(setup)))
            self.assertEqual(struct.unpack_from('!i', exact(sock, 48), 20)[0], 0)
        # Wait for a recognized capture layout before issuing the single render.
        sock.sendall(submit(3, 1, 2, length=512, iso=[(n*64, 64) for n in range(8)]))
        self.process.stdin.write('audio\n')
        self.process.stdin.flush()
        self.assertEqual(struct.unpack_from('!ii', exact(sock, 48), 20), (0, 432))
        exact(sock, 432 + 128)
        pcm = b''.join(bytes((0x60, 32, n+1, 0xc0, 0x81, 0)) + bytes(192) for n in range(8))
        started = time.monotonic()
        sock.sendall(submit(4, 0, 2, pcm, iso=[(n*198, 198) for n in range(8)]))
        header, slots = exact(sock, 48), exact(sock, 128)
        # Admission lasts ~88 ms. Missing the wake incurs the 2 s idle timeout.
        self.assertLess(time.monotonic() - started, 1.5)
        self.assertEqual(struct.unpack_from('!II', header), (3, 4))
        self.assertEqual(struct.unpack_from('!ii', header, 20), (0, 0))
        self.assertEqual(struct.unpack_from('!ii', header, 32), (8, 8))
        self.assertEqual([struct.unpack_from('!i', slots, n*16+12)[0] for n in range(8)], [-18]*8)
