#!/usr/bin/env python3
import socket
import struct
import sys
import time
import uuid
from contextlib import ExitStack


def padded(value):
    return value + bytes(-len(value) % 4)


def osc(path, tags="", *values):
    result = padded(path.encode() + b"\0") + padded(b"," + tags.encode() + b"\0")
    for tag, value in zip(tags, values):
        if tag == "s":
            result += padded(value.encode() + b"\0")
        elif tag == "b":
            result += struct.pack("!i", len(value)) + padded(value)
        else:
            result += struct.pack("!q" if tag == "h" else "!i", value)
    return result


def relay_reply(packet):
    path = packet.split(b"\0", 1)[0]
    offset = (len(path) + 4) & ~3
    tags = packet[offset:].split(b"\0", 1)[0]
    offset += (len(tags) + 4) & ~3
    return path, tags, packet[offset:]


class Client:
    def __init__(self, stack, server, name, opt_in=True):
        self.server = server
        self.tcp = stack.enter_context(socket.create_connection(server, timeout=2))
        self.stream = stack.enter_context(self.tcp.makefile("rb"))
        self.pending = {}
        self.udp = stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
        self.udp.bind(("127.0.0.1", 0))
        self.udp.settimeout(0.25)
        local_ip, local_port = self.udp.getsockname()
        tags = "sssisi"
        args = (name, "", local_ip, local_port, local_ip, local_port)
        if opt_in:
            tags += "hi"
            args += (1, 1)
        self.send_tcp("/aoo/server/login", tags, *args)
        tags, data = self.recv_tcp(b"/aoo/client/login")
        assert data[:4] == struct.pack("!i", 1)
        if opt_in:
            assert tags == b",isihhh"
            self.auth = struct.unpack("!qqq", data[12:])
        else:
            assert tags == b",is"

    def send_tcp(self, path, tags, *args):
        packet = osc(path, tags, *args).replace(b"\xdb", b"\xdb\xdd").replace(b"\xc0", b"\xdb\xdc")
        self.tcp.sendall(b"\xc0" + packet + b"\xc0")

    def recv_tcp(self, expected):
        if expected in self.pending:
            return self.pending[expected].pop(0)
        while True:
            packet = bytearray()
            while True:
                char = self.stream.read(1)
                assert char, "signaling socket closed"
                if char == b"\xc0":
                    if packet:
                        break
                else:
                    packet += char
            packet = bytes(packet).replace(b"\xdb\xdc", b"\xc0").replace(b"\xdb\xdd", b"\xdb")
            path, tags, data = relay_reply(packet)
            if path == expected:
                return tags, data
            self.pending.setdefault(path, []).append((tags, data))

    def register(self):
        self.udp.sendto(osc("/aoo/server/relay/hello", "hhh", *self.auth), self.server)
        path, _, data = relay_reply(self.udp.recv(2048))
        assert path == b"/aoo/client/relay/challenge"
        key1, key2, nonce = struct.unpack("!qqq", data)
        assert (key1, key2) == self.auth[1:]
        self.udp.sendto(osc("/aoo/server/relay/confirm", "hhhh", *self.auth, nonce), self.server)
        assert relay_reply(self.udp.recv(2048))[0] == b"/aoo/client/relay/ready"

    def join(self, room):
        self.send_tcp("/aoo/server/group/join", "ss", room, "")
        self.recv_tcp(b"/aoo/client/group/join")

    def datagram(self, recipient, payload, auth=None):
        return osc("/aoo/server/relay/data", "hhhhb", *(auth or self.auth), recipient.auth[0], payload)

    def send(self, recipient, payload, auth=None):
        self.udp.sendto(self.datagram(recipient, payload, auth), self.server)

    def receive(self, sender):
        path, _, data = relay_reply(self.udp.recv(2048))
        assert path == b"/aoo/client/relay/data"
        key1, key2, relay_id, size = struct.unpack("!qqqi", data[:28])
        assert (key1, key2) == self.auth[1:]
        assert relay_id == sender.auth[0]
        return data[28:28 + size]

    def expect_no_packet(self):
        try:
            self.udp.recv(2048)
        except TimeoutError:
            return
        raise AssertionError("unexpected relay packet")


def main():
    server = ("127.0.0.1", int(sys.argv[1]))
    suffix = uuid.uuid4().hex[:10]
    room = "relay-test-" + suffix
    with ExitStack() as stack:
        left = Client(stack, server, "Left" + suffix)
        right = Client(stack, server, "Right" + suffix)
        legacy = Client(stack, server, "Old" + suffix, opt_in=False)
        other_ip = stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
        other_ip.bind(("127.0.0.2", 0))
        other_ip.settimeout(0.25)
        other_ip.sendto(osc("/aoo/server/relay/hello", "hhh", *left.auth), server)
        try:
            other_ip.recv(2048)
        except TimeoutError:
            pass
        else:
            raise AssertionError("UDP registration accepted from a different TCP peer IP")
        print("UDP registration requires the TCP peer IP")
        for client in (left, right):
            client.register()
        left.join(room)
        right.join(room)
        legacy.join(room)
        tags, _ = legacy.recv_tcp(b"/aoo/client/peer/join")
        assert tags == b",sssisih"
        print("Legacy login and peer roster retain the original format")
        left.send(right, b"left-to-right")
        right.send(left, b"right-to-left")
        assert right.receive(left) == b"left-to-right"
        assert left.receive(right) == b"right-to-left"
        print("Authenticated same-room forwarding works in both directions")

        wrong_key = (left.auth[0], left.auth[1] ^ 1, left.auth[2])
        left.send(right, b"bad-key", wrong_key)
        unauthorized_socket = stack.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
        unauthorized_socket.sendto(left.datagram(right, b"wrong-address"), server)
        left.send(right, b"x" * 1201)
        right.expect_no_packet()
        print("Wrong key, unverified UDP address, and oversized payload are dropped")

        # Send a burst, then prove the sender's shared cap also applies to a second recipient.
        third = Client(stack, server, "Third" + suffix)
        third.register()
        third.join(room)
        payload_size = 1200
        packet_charge = payload_size + 112
        sender_rate = 2 * 1024 * 1024
        sender_burst = 128 * 1024
        batch_size = 32
        interval = 0.005
        excess_per_batch = batch_size * packet_charge - sender_rate * interval
        batch_count = int(4 * sender_burst / excess_per_batch) + 1
        packet = left.datagram(right, b"x" * payload_size)
        probes = {
            struct.pack("!I", i) + bytes(payload_size - 4) for i in range(batch_count)
        }
        start = time.monotonic()
        for i, probe in enumerate(probes):
            delay = start + i * interval - time.monotonic()
            if delay > 0:
                time.sleep(delay)
            for _ in range(batch_size - 1):
                left.udp.sendto(packet, server)
            left.send(third, probe)
        elapsed = time.monotonic() - start
        assert batch_count * batch_size * packet_charge > sender_burst + sender_rate * elapsed, (
            "burst was too slow to exercise the cap"
        )
        received = set()
        while True:
            try:
                received.add(third.receive(left))
            except TimeoutError:
                break
        assert received < probes and received, (
            f"expected partial delivery to the second recipient, got {len(received)}/{len(probes)}"
        )
        left.send(third, b"after-refill")
        assert third.receive(left) == b"after-refill"
        print("Sender bandwidth cap is shared across recipients")

        left.send_tcp("/aoo/server/group/leave", "s", room)
        left.recv_tcp(b"/aoo/client/group/leave")
        left.join(room + "-other")
        time.sleep(0.3)
        left.send(third, b"cross-room")
        third.expect_no_packet()
        print("Forwarding stops when a sender no longer shares a room")

    with ExitStack() as stack:
        reconnected = Client(stack, server, "Left" + suffix)
        reconnected.register()
        print("Server accepts a new login and relay registration after all clients disconnect")


if __name__ == "__main__":
    main()
