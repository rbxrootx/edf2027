"""Launch a LAN co-op host with one token for player-2 input, video and audio."""

from __future__ import annotations

from dataclasses import dataclass
import ipaddress
from pathlib import Path
import re
import secrets
import shlex
import socket
import threading

from game_launch import launch_game
from lan_audio import open_audio_sockets, serve_audio
from lan_video import open_video_listener, serve_video


TOKEN = re.compile(r"[0-9a-fA-F]{16}\Z")


def lan_addresses() -> tuple[str, ...]:
    """Likely LAN IPv4 addresses, ordered with the default route first."""
    candidates = []
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.connect(("192.0.2.1", 9))
            candidates.append(probe.getsockname()[0])
    except OSError:
        pass
    try:
        candidates.extend(socket.gethostbyname_ex(socket.gethostname())[2])
    except OSError:
        pass
    found = []
    for address in candidates:
        try:
            ip = ipaddress.IPv4Address(address)
        except ipaddress.AddressValueError:
            continue
        if ip.is_private and not ip.is_loopback and not ip.is_link_local and address not in found:
            found.append(address)
    return tuple(found) if found else ("127.0.0.1",)


def lan_address() -> str:
    """Best local IPv4 guess for callers that need one address."""
    return lan_addresses()[0]


def join_command(address: str, token: str, pad_port: int = 34817,
                 video_port: int = 34818, audio_port: int = 34820) -> str:
    ipaddress.IPv4Address(address)
    if (not TOKEN.fullmatch(token) or int(token, 16) == 0 or
            not all(1 <= port <= 65535 for port in (pad_port, video_port, audio_port))):
        raise ValueError("invalid LAN join details")
    return (f"python tools/lan_client.py {address} --token {token} "
            f"--pad-port {pad_port} --video-port {video_port} --audio-port {audio_port}")


@dataclass(frozen=True)
class LanJoinDetails:
    host: str
    token: str
    pad_port: int = 34817
    video_port: int = 34818
    audio_port: int = 34820


def parse_join_command(command: str) -> LanJoinDetails:
    """Read the host invitation as data; never execute its pasted command text."""
    try:
        parts = shlex.split(command)
        if len(parts) < 5 or parts[0].casefold() not in ("python", "python3", "py") or \
                Path(parts[1]).name.casefold() != "lan_client.py":
            raise ValueError
        host = str(ipaddress.IPv4Address(parts[2]))
        values = {"--pad-port": 34817, "--video-port": 34818, "--audio-port": 34820}
        token = None
        if len(parts[3:]) % 2:
            raise ValueError
        seen = set()
        for option, value in zip(parts[3::2], parts[4::2]):
            if option in seen or option not in ("--token", *values):
                raise ValueError
            seen.add(option)
            if option == "--token":
                token = value
            else:
                values[option] = int(value)
        if token is None or not TOKEN.fullmatch(token) or int(token, 16) == 0 or \
                not all(1 <= value <= 65535 for value in values.values()) or \
                len(set(values.values())) != len(values):
            raise ValueError
        return LanJoinDetails(host, token, values["--pad-port"], values["--video-port"],
                              values["--audio-port"])
    except (ValueError, IndexError) as error:
        raise ValueError("Paste the complete LAN join command copied by the host") from error


@dataclass
class LanHostSession:
    process: object
    token: str
    pad_port: int
    video_port: int
    audio_port: int
    stop_event: threading.Event
    video_thread: threading.Thread
    audio_thread: threading.Thread

    def stop_streams(self) -> None:
        self.stop_event.set()
        self.video_thread.join(timeout=3)
        self.audio_thread.join(timeout=3)


def launch_lan_host(executable: Path, paths: dict[str, Path],
                    pad_port: int = 34817, video_port: int = 34818,
                    audio_port: int = 34820, audio_ingest_port: int = 34819,
                    bind: str = "0.0.0.0", token: str | None = None) -> LanHostSession:
    ports = (pad_port, video_port, audio_port, audio_ingest_port)
    if not all(1 <= port <= 65535 for port in ports) or len(set(ports)) != len(ports):
        raise ValueError("LAN ports must be distinct and within 1..65535")
    token = token or secrets.token_hex(8)
    if not TOKEN.fullmatch(token) or int(token, 16) == 0:
        raise ValueError("LAN token must be 16 nonzero hex digits")
    listener = open_video_listener(bind, video_port)
    try:
        audio_sockets = open_audio_sockets(bind, audio_port, audio_ingest_port)
    except BaseException:
        listener.close()
        raise
    stop_event = threading.Event()
    video_thread = threading.Thread(
        target=serve_video,
        args=(bind, video_port, token),
        kwargs={"stop_event": stop_event, "listener": listener}, daemon=False)
    video_thread.start()
    audio_thread = threading.Thread(
        target=serve_audio,
        args=(bind, audio_port, audio_ingest_port, token),
        kwargs={"stop_event": stop_event, "sockets": audio_sockets}, daemon=False)
    audio_thread.start()
    try:
        process = launch_game(executable, paths, {
            "edf_net_pad_port": str(pad_port), "edf_net_pad_token": token,
            "edf_net_audio_port": str(audio_ingest_port)})
    except BaseException:
        stop_event.set()
        video_thread.join(timeout=3)
        audio_thread.join(timeout=3)
        raise
    return LanHostSession(process, token, pad_port, video_port, audio_port,
                          stop_event, video_thread, audio_thread)
