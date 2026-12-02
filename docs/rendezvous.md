# Private-match rendezvous

How the client decides which server brokers an "open to friends" private match, why it is built the
way it is, how to change the server, and what is still unproven. Read this before touching
`nat.cpp`'s rendezvous constants or `rendezvous.*`. For hosting our own server, see
[rendezvous-dedivison-plan.md](rendezvous-dedivison-plan.md) (a plan, not implemented).

## What the rendezvous does

A private match normally needs a reachable endpoint. When the host has no port-forward, the client
hole-punches instead: the host registers a random **token** with a rendezvous server, the server
reflects the host's public endpoint (STUN-style) and relays each side's candidate addresses, and the
two clients punch through their NATs. Everything is UDP on port **20810**, framed as
`0xFF 0xFF 0xFF 0xFF` + command + `' '` + space-separated fields (built by
`rendezvous::build_packet`, sent through `network::send_data`).

| command | direction | payload | meaning |
| --- | --- | --- | --- |
| `privRegister` | host → server | `<token> [lan] [vpn]` | register / keepalive (re-sent every 5 s) |
| `privRegisterAck` | server → host | `ip:port` | your observed public endpoint |
| `privJoin` | joiner → server | `<token>` | ask for the host behind this token |
| `privPeer` | server → both | `<token> <cand>...` | peer candidates to punch toward |
| `privReject` | server → joiner | reason | session gone |
| `punch` / `punchAck` | peer ↔ peer | `<token>` | open the NAT, confirm the path |

## Which server is used

1. `rendezvousServerIP` / `rendezvousServerPort` (dvars) — a player's explicit choice, wins.
2. `RENDEZVOUS_DEFAULT_HOST` (`master.cbservers.xyz`) — the compiled default, the only live
   implementation of the protocol.
3. `RENDEZVOUS_BACKUP_HOST` — **only for the shipped default**, and only when the configured host is
   exactly `RENDEZVOUS_DEFAULT_HOST` and does not resolve. It equals the default today, so the
   failover never fires; it exists so the default can move to our own host without stranding
   players if ours is down.

An override is **never** failed over. Silently redirecting a player who pointed at their own
server would hand their match token and LAN/VPN candidates to a third party they did not choose,
and would hide the fact that their server is down. Their failure is reported by the "could not
resolve rendezvous server" warning instead.

**Never ship a default that does not resolve.** An earlier build defaulted to `master.codhq.xyz`,
which never existed in DNS; the symptom was "private matches are broken" plus a failed lookup every
session.

### Non-blocking, one lookup per config, retried

- `resolver::endpoint()` never performs DNS on the calling thread. A cold or failed key posts a
  lookup to `scheduler::pipeline::async` and returns `""` for that tick.
- One lookup per key at a time, where the key is `host:port|backup` — so a result is never served
  to a config it was not resolved for.
- A failed lookup **re-arms** on the next tick, so a machine that starts offline recovers without a
  restart. A failure never sticks.
- Failed resolution is not fatal: hosting continues (the direct / LAN / VPN paths never consult the
  rendezvous) and a joiner falls back to the host's advertised endpoint after its 12 s deadline.

## Code map

| file | holds |
| --- | --- |
| `src/client/component/rendezvous.hpp/.cpp` | server selection only: `resolve_ipv4`, `resolver` (async lookup + cache + optional backup), `build_packet`. Game-free so the harness can drive it. |
| `src/client/component/host_endpoints.hpp/.cpp` | the direct-join side: `make_address`, `local_ip`, `discover` (LAN + Radmin/Hamachi), `preferred` (public > VPN > LAN). Uses no rendezvous state. |
| `src/client/component/nat.cpp` | the constants above, `rendezvousServerIP/Port` + `nat_open`/`nat_autoOpen` dvars, `send_to_rendezvous`, host keepalive (`update_host_session`, 5 s), joiner (`begin_join`, 12 s deadline), `privPeer`/`punch`/`punchAck` handlers, `get_rendezvous` (host a peer is told about), `get_host_endpoint` (direct/LAN/VPN path). |
| `src/client/component/discord.cpp` | `get_join_transport()` puts `nat::get_rendezvous()`'s host into the invite/launcher transport. |
| `src/client/component/ipc.cpp` | streams presence and that transport to whatever implements `\\.\pipe\codhq-launcher`. |
| `tests/rendezvous/` | the harness that compiles `rendezvous.cpp` and drives it on a plain Windows box. |

## Changing the server

- **One session, no rebuild:** `set rendezvousServerIP master.example.xyz` (port via
  `rendezvousServerPort`). No failover applies to it.
- **New shipped default:** change `RENDEZVOUS_DEFAULT_HOST` in `nat.cpp`, rebuild, confirm with
  `tests/rendezvous` (section 1 must pass with no failover warning).
- **Host our own with a safety net:** set `RENDEZVOUS_DEFAULT_HOST` to our host and leave
  `RENDEZVOUS_BACKUP_HOST` on the live CB host. Default users then stay online if ours is down, with
  a single console warning naming both hosts.

## Testing

```
tests\rendezvous\build.bat
tests\rendezvous\out\rendezvous_harness.exe
```

The harness compiles `rendezvous.cpp` and `host_endpoints.cpp` (the client's own sources) and checks:
shipped default resolves directly; override precedence; a dead override is *not* redirected; the
compiled default fails over to the backup and reports once; total DNS failure over consecutive ticks
(nothing blocks, the lookup re-arms); hosting still has a working endpoint while every lookup fails;
the `privRegister` datagram byte-for-byte on loopback.

What it cannot cover, because it needs two machines and the retail game: the real punch handshake,
`privPeer`/`privRegisterAck` from the live server, UPnP mapping, and the game-thread glue
(`SV_Loaded`/`CL_IsCgameInitialized`, the `host_token` RNG, `net_port`).

To run that part by hand, follow [nat-two-machine-test.md](nat-two-machine-test.md): procedure, the
exact console lines that prove a completed punch, and how to read each failure shape.

## Known limits

- Stock AlterWare clients have no punch code at all: with them, use LAN, port-forward, a VPN
  (Radmin/Hamachi) or `connect ip:port`.
- No process of ours implements the `codhq-launcher` pipe yet, so the invite / join-request toasts
  are unreachable; in-client friends and Discord invites are the working paths.
- The rendezvous only brokers *private* matches. The public server browser uses AlterWare's master
  (`server.alterware.dev:20810`, dvar `masterServerIP`) and is unaffected by anything here.
