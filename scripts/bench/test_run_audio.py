import unittest

import numpy as np

from run_audio import peer_ports, zero_runs


class PeerPortsTest(unittest.TestCase):
    def test_partial_registration_is_not_ready(self):
        before = {"system:capture_1"}
        partial = before | {"SonoRoom:in_1"}
        self.assertIsNone(peer_ports(partial, before, "SonoRoom"))
        complete = partial | {"SonoRoom:in_2", "SonoRoom:out_1"}
        self.assertEqual(peer_ports(complete, before, "SonoRoom"),
                         ("SonoRoom:in_1", "SonoRoom:in_2", "SonoRoom:out_1"))

    def test_ports_must_belong_to_one_new_client(self):
        before = {"SonoBus:in_1", "SonoBus:in_2", "SonoBus:out_1"}
        partial = before | {"SonoBus-01:in_1", "SonoBus-01:in_2", "Other:out_1"}
        self.assertIsNone(peer_ports(partial, before, "SonoBus"))
        self.assertEqual(peer_ports(partial | {"SonoBus-01:out_1"}, before, "SonoBus"),
                         ("SonoBus-01:in_1", "SonoBus-01:in_2", "SonoBus-01:out_1"))


class ZeroRunsTest(unittest.TestCase):
    def test_callback_artifact_and_unaligned_gap(self):
        audio = np.ones(768)
        audio[128:256] = 0
        audio[300:600] = 0
        self.assertEqual(zero_runs(audio, {0: 0, 128: 128, 256: 128}, [130], 0, len(audio)), [
            {"start_ms": 2.667, "frames": 128, "jack_aligned": True},
            {"start_ms": 6.25, "frames": 300, "jack_aligned": False},
        ])
