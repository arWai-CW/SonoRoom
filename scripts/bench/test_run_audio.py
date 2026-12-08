import unittest

from run_audio import peer_ports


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
