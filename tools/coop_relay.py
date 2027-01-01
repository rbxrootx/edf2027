"""Private two-player EDF datagram relay. No third-party service or VPN."""
from __future__ import annotations

import argparse
import errno
import hmac
import re
import secrets
import socket
import struct
import time
from dataclasses import dataclass, field

HEADER = struct.Struct("!4sBB8sQ")
TAG = 32
MAX_PACKET = HEADER.size + 1500 + TAG
IDLE = 8.0
HELLO, DATA, WAITING, PAIRED, LEAVE = range(5)


@dataclass
class Peer:
    address: tuple[str, int]
    session: bytes
    last: float
    serial: int = 0
    window: int = 0
    tokens: float = 600

    def accept(self, sequence: int, now: float) -> bool:
        if sequence <= 0 or sequence + 64 <= self.serial:
            return False
        tokens = min(600, self.tokens + (now - self.last) * 500)
        if tokens < 1:
            return False
        if sequence > self.serial:
            self.window = (self.window << min(64, sequence - self.serial)) & ((1 << 64) - 1)
            self.serial = sequence
        bit = 1 << (self.serial - sequence)
        if self.window & bit:
            return False
        self.last = now
        self.tokens = tokens - 1
        self.window |= bit
        return True


@dataclass
class Relay:
    key: bytes = field(default_factory=lambda: secrets.token_bytes(32), repr=False)
    peers: dict[int, Peer] = field(default_factory=dict)
    retired: dict[int, tuple[bytes, float]] = field(default_factory=dict)

    def handle(self, message: bytes, address: tuple[str, int], now: float):
        if not HEADER.size + TAG <= len(message) <= MAX_PACKET:
            return None
        body, mac = message[:-TAG], message[-TAG:]
        magic, role, kind, session, sequence = HEADER.unpack_from(body)
        if magic != b"EDF2" or role > 1 or kind not in (HELLO, DATA, LEAVE) or sequence == 0:
            return None
        if (len(body) > HEADER.size) != (kind == DATA):
            return None
        if not hmac.compare_digest(mac, hmac.digest(self.key, body, "sha256")):
            return None
        for seat, peer in list(self.peers.items()):
            if now - peer.last >= IDLE:
                del self.peers[seat]
        peer = self.peers.get(role)
        other = self.peers.get(1 - role)
        if other and other.address == address:
            return None
        if not peer:
            # A previous client's in-flight heartbeat must not take its seat
            # back from a player who just rejoined from a fresh socket.
            retired, deadline = self.retired.get(role, (b"", 0.0))
            if kind != HELLO or (session == retired and now < deadline):
                return None
            peer = self.peers[role] = Peer(address, session, now)
        if peer.address != address or peer.session != session or not peer.accept(sequence, now):
            return None
        if kind == LEAVE:
            self.retired[role] = session, now + IDLE
            del self.peers[role]
            return None
        if kind == HELLO:
            reply = HEADER.pack(b"EDF2", role, PAIRED if other else WAITING, session, sequence)
            return reply + hmac.digest(self.key, reply, "sha256"), address
        if other:
            return message, other.address
        return None


def serve(sock: socket.socket, relay: Relay, stop=None):
    sock.settimeout(0.5)
    while not stop or not stop.is_set():
        try:
            packet, sender = sock.recvfrom(MAX_PACKET + 1)
            result = relay.handle(packet, sender, time.monotonic())
            if result:
                sock.sendto(*result)
        except (socket.timeout, ConnectionResetError, ConnectionRefusedError):
            continue
        except OSError as error:
            # Windows UDP reports an oversized datagram as WSAEMSGSIZE.
            # Losing one datagram must not close the other player's room.
            transient = (errno.EMSGSIZE, errno.ENOBUFS, errno.ENETUNREACH, errno.EHOSTUNREACH)
            if error.errno in transient or getattr(error, "winerror", None) in (10040, 10051, 10055, 10065):
                continue
            raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--advertise", required=True, help="Reachable public DNS name or IPv4 address")
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=27719)
    args = parser.parse_args()
    if not re.fullmatch(r"[a-zA-Z0-9.-]{1,253}", args.advertise) or not 0 < args.port <= 65535:
        parser.error("Use --advertise hostname and --port 1..65535.")
    relay = Relay()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind((args.bind, args.port))
        print("Paste this private ticket on the host PC in Multiplayer > Online Co-op > Host Game.")
        print(f"edf-relay://{args.advertise}:{args.port}/{relay.key.hex()}", flush=True)
        print("Stop with Ctrl+C. Restart to revoke the ticket.")
        try:
            serve(sock, relay)
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
