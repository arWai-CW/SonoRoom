#!/usr/bin/env python3
import sys
import uuid
from contextlib import ExitStack

from test_aoo_relay import Client, padded


COMMAND = "/aoo/server/group/reverb"
STATUS = b"/aoo/client/group/reverb"


def request(client, room, operation=0):
    client.send_tcp(COMMAND, "si", room, operation)


def status(client, room, host):
    actual = client.recv_tcp(STATUS)
    assert actual == (b",ss", padded(room.encode() + b"\0") + padded(host.encode() + b"\0"))


def main():
    endpoint = ("127.0.0.1", int(sys.argv[1]))
    suffix = uuid.uuid4().hex[:10]
    room = "reverb-" + suffix
    left_name, right_name, guest_name = ("Left" + suffix, "Right" + suffix, "Guest" + suffix)

    with ExitStack() as other:
        right = Client(other, endpoint, right_name)
        right.join(room)
        request(right, room)
        status(right, room, "")
        with ExitStack() as first:
            left = Client(first, endpoint, left_name)
            left.join(room)
            request(left, room, 1)
            status(left, room, left_name)
            status(right, room, left_name)
            guest = Client(other, endpoint, guest_name)
            guest.join(room)
            request(guest, room)
            status(guest, room, left_name)
            request(right, room, 1)
            status(right, room, left_name)
            request(right, room, 2)
            status(right, room, left_name)
            request(left, room, 2)
            for member in (left, right, guest):
                status(member, room, "")
            request(left, room, 1)
            for member in (left, right, guest):
                status(member, room, left_name)
        status(right, room, "")
        status(guest, room, "")
        request(guest, room, 1)
        status(right, room, guest_name)
        status(guest, room, guest_name)
    print("First claim wins; late joiners see the host; release and disconnect free the room slot")


if __name__ == "__main__":
    main()
