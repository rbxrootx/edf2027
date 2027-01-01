import hmac
from pathlib import Path
import socket
import sys
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from coop_relay import HEADER, IDLE, LEAVE, MAX_PACKET, Relay, serve
from mod_manager import Mod, content_digest
from online_coop import launch_online


def test_launcher_uses_local_game_and_its_own_menu():
    with patch("online_coop.launch_game") as game:
        paths = {"game_data_root": Path("my game")}
        launch_online(Path("edf2027.exe"), paths, [])
        game.assert_called_once_with(Path("edf2027.exe"), paths,
                                     environment={"EDF_COOP_PAGE": "online", "EDF_COOP_CONTENT": ""})


def test_independent_install_paths_and_content_mismatch(tmp_path):
    mods = []
    for name in ("my pc", "friend"):
        root = tmp_path / name
        (root / "assets").mkdir(parents=True)
        (root / "assets" / "custom.foo").write_bytes(b"test")
        (root / "scripts").mkdir()
        (root / "scripts" / "mission.cfg").write_text("spawn ant 5\n")
        mods.append(Mod(root, "test", "Test", "1.0", ()))
    a, b = mods
    assert len(content_digest([a])) == 64
    assert content_digest([a]) == content_digest([b])
    (a.root / "assets" / "custom.foo").write_bytes(b"other")
    assert content_digest([a]) != content_digest([b])
    (b.root / "assets" / "custom.foo").write_bytes(b"other")
    (b.root / "scripts" / "mission.cfg").write_text("spawn ant 7\n")
    assert content_digest([a]) != content_digest([b])


def frame(relay, role, seq, data=b"", *, session=b"session1", leave=False):
    body = HEADER.pack(b"EDF2", role, LEAVE if leave else int(bool(data)), session, seq) + data
    return body + hmac.digest(relay.key, body, "sha256")


def test_private_pair_only_rejects_uninvited_and_stale_traffic():
    relay = Relay()
    one, two, extra = (("127.0.0.1", n) for n in (12340, 12341, 12342))
    assert relay.handle(frame(Relay(), 0, 1), extra, 1) is None
    assert relay.handle(frame(relay, 0, 1), one, 1)[1] == one
    assert relay.handle(frame(relay, 1, 1), one, 1) is None
    assert relay.handle(frame(relay, 1, 1), two, 1)[1] == two
    assert relay.handle(frame(relay, 1, 2), extra, 2) is None
    live = frame(relay, 0, 4, b"guest input")
    assert relay.handle(live, one, 2) == (live, two)
    assert relay.handle(live, one, 2) is None
    assert relay.handle(frame(relay, 0, 2, b"delayed"), one, 2)
    assert relay.handle(frame(relay, 1, 3, b"z" * 1501), two, 2) is None
    assert relay.handle(frame(relay, 0, 5, b"expired"), one, 3 + IDLE) is None
    assert not relay.peers


def test_clean_session_can_rejoin_immediately():
    relay = Relay()
    host, guest, other = (("127.0.0.1", n) for n in (12400, 12401, 12402))
    assert relay.handle(frame(relay, 0, 1), host, 1)
    assert relay.handle(frame(relay, 1, 1), guest, 1)
    close = frame(relay, 1, 4, leave=True)
    assert relay.handle(close, other, 1.1) is None and 1 in relay.peers
    assert relay.handle(close, guest, 1.2) is None and 1 not in relay.peers
    assert relay.handle(frame(relay, 1, 3), guest, 1.3) is None
    assert relay.handle(frame(relay, 1, 1, session=b"session2"), other, 1.4)
    assert relay.handle(close, guest, 1.5) is None and 1 in relay.peers
    data = frame(relay, 0, 2, b"new frame")
    assert relay.handle(data, host, 1.6) == (data, other)


def test_repeated_old_packet_does_not_refresh_idle_timeout():
    relay = Relay()
    address = ("127.0.0.1", 12341)
    ping = frame(relay, 0, 1)
    assert relay.handle(ping, address, 1)
    assert relay.handle(ping, address, IDLE) is None
    assert relay.handle(frame(relay, 0, 2, b"late"), address, IDLE + 1) is None
    assert not relay.peers


def test_real_udp_relay_both_directions():
    relay, done = Relay(), threading.Event()
    with (socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server,
          socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as host,
          socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as guest):
        server.bind(("127.0.0.1", 0))
        worker = threading.Thread(target=serve, args=(server, relay, done), daemon=True)
        worker.start()
        try:
            for side, peer in enumerate((host, guest)):
                peer.settimeout(2)
                peer.connect(server.getsockname())
                peer.send(b"x" * (MAX_PACKET + 1024))
                peer.send(frame(relay, side, 1))
                assert HEADER.unpack_from(peer.recv(2048))[2] == 2 + side
            for side, (sender, receiver) in enumerate(((host, guest), (guest, host))):
                packet = frame(relay, side, 2, b"game data")
                sender.send(packet)
                assert receiver.recv(2048) == packet
        finally:
            done.set()
            worker.join(2)
    assert not worker.is_alive()
