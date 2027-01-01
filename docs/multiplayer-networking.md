# Multiplayer transport and security

## Transport choice

The game uses upstream ENet for gameplay UDP transport. ENet carries reliable
control and chat messages separately from unreliable movement snapshots. FiveM's
open source client and server also use ENet, with their own routing, connection
tokens, protocol, and game-specific behavior around it. Those Cfx layers are
not drop-in EDF libraries.

- [FiveM client ENet transport](https://github.com/citizenfx/fivem/blob/master/code/components/net/src/NetLibraryImplV2.cpp)
- [FiveM server ENet transport](https://github.com/citizenfx/fivem/blob/master/code/components/citizen-server-impl/src/GameServerNet.ENet.cpp)

Libsodium supplies cryptographic primitives. The Windows package carries the
upstream libsodium 1.0.22 runtime; Linux self-host builds use the distribution's
libsodium development package.

- [Libsodium key exchange](https://doc.libsodium.org/key_exchange)
- [Ed25519 signatures](https://doc.libsodium.org/public-key_cryptography/public-key_signatures)
- [XChaCha20-Poly1305 AEAD](https://doc.libsodium.org/secret-key_cryptography/aead/chacha20-poly1305)

## Gameplay handshake and packet protection

Protocol 24 uses wire version 14. Both game clients and servers must come
from the same build. The client sends
an ephemeral X25519 public key and a random nonce. The server replies with its
own ephemeral key, nonce, random session ID, and persistent Ed25519 public key.
The signature covers the ordered ephemeral keys, both random nonces, challenge
nonce, protocol version, and full port build fingerprint. The client rejects an
invalid signature or mismatched nonce before opening a session.

On first contact, the client saves the server signing-key fingerprint for the
canonical host and port in its per-user configuration directory. Later key
changes fail closed and show both fingerprints plus the pin file location. The
F5 connection status shows the full verified fingerprint. Trust-on-first-use
protects later connections from key substitution; it cannot prove the identity
of a server during the very first connection. Remove the pin only when the
operator confirms an expected key rotation.

After the signed challenge, both directions use separate `crypto_kx` session
keys and XChaCha20-Poly1305. Every subsequent gameplay packet, including the
encrypted Authenticate and Welcome messages, is sealed; there is no plaintext
fallback. The envelope adds a monotonic sequence number and authenticates the
protocol version, ENet channel, session ID, and sequence. A 1,024-packet replay
window accepts legitimate cross-channel reordering and commits a sequence only
after the authentication tag verifies. The application cap is 4,096 bytes including the
envelope. ENet can fragment reliable mission history for delivery.

## Private rooms

See [Online and LAN co-op](lan-coop.md) for the native menu flow and
verification limits. Direct invites use UDP 27717 on the hosting PC by
default. LAN discovery on UDP 27718 is optional. A private relay accepts
UDP 27719 by default, with outbound traffic from both clients. Neither
route requires Tailscale. Run the optional directory on another port if
the same machine also runs a relay.

A direct invite contains the advertised host and a fresh room code. A relay
invite adds a routing ticket. The game treats a pasted invite as endpoint
data. It never executes the text as a command. The room code, optional loaded
mod fingerprint and Wing Diver equipment IDs travel in the sealed authentication
message. A room can mix starter and full catalogs when everyone uses default
equipment. Custom Wing Diver loadouts require matching arsenal versions.

The optional `tools/coop_relay.py` process has one pair of role-bound UDP
endpoints. A game-side bridge on each PC wraps ENet datagrams in a
ticket-authenticated header. Hello messages renew the binding. A clean leave
frees it for a new socket and an idle binding expires after eight seconds.
The relay sees traffic timing, IP addresses and datagram sizes. The game still
performs the normal signed handshake and packet protection. A relay client
scopes its host identity pin to the ticket because its local proxy port can
change. Treat both tickets and invites as private.

The server creates a 32-byte random seed in `identity.edfkey` on first start and
derives its Ed25519 signing key from that seed. Keep the file private and back
it up with the server data; losing it changes the fingerprint clients have
pinned. Docker Compose stores it in the persistent `server-state` volume while
mounting scripts read-only. `--identity-file` selects another path.

## Remaining multiplayer limits

The directory and LAN discovery messages remain unauthenticated. A directory
listing is only a hint; direct gameplay connections perform their own signed
handshake. The protocol does not have player accounts, bans, permissions, or
anti-cheat. In a rendered two-player session the host simulates both
soldiers, including their weapons and damage. The guest predicts movement
and applies host corrections. Native ant identities, explicit custom wave
identities and map damage use separate, bounded records. The host cannot
send an arbitrary guest memory address, object path or console command via
these records. Other native simulation, local effects and progression can
still diverge. A standalone server does not run EDF's native simulation.

Keep the directory under your control and only admit players you trust. The
secure transport protects gameplay packets and server identity after the first
connection; it does not make the simulation server-authoritative or provide
player identity.
