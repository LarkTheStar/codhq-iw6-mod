# Hosting the rendezvous on dedivison.xyz — plan (not implemented)

**Status: plan only.** Nothing in this document is written, deployed or wired into the client. The
client already supports it: point `rendezvousServerIP` at any host that speaks the protocol below.

## 1. What the client expects on the wire

- **Transport:** UDP, port **20810** (client dvar `rendezvousServerPort`). No TCP, no TLS, no HTTP.
- **Framing:** every datagram is `0xFF 0xFF 0xFF 0xFF` + command + `' '` + space-separated fields.
  There is no length prefix and no checksum beyond UDP's. The client hands the whole datagram to its
  command dispatcher, which splits at the first space.
- **From the client:**
  - `privRegister <token> [<lan>] [<vpn>]` — sent every 5 s while a match is open to friends. Token
    is 16 hex chars; candidates are `ip:port` (LAN and, if present, a Radmin/Hamachi address).
  - `privJoin <token>` — sent on join, retried once a second for up to 12 s.
- **To the client** (the only three it parses):
  - `privRegisterAck <ip:port>` — the host's observed public endpoint. Becomes the host's advertised
    fallback endpoint and drives UPnP mapping refresh.
  - `privPeer <token> <cand> [<cand>...]` — candidates the receiver should punch toward.
  - `privReject <reason>` — session unknown/expired; the joiner falls straight to its direct
    fallback instead of waiting out the deadline.
- **Peer to peer, never to the server:** `punch <token>`, `punchAck <token>`.
- **Timing budget:** host keepalive 5 s (expire sessions after ~15 s), joiner patience 12 s, punch
  window 10 s. Answer `privJoin` in well under a second.

## 2. Behaviour the server must implement (the whole spec)

State: `token -> { host_addr, host_candidates[], expires_at }`.

1. `privRegister`: upsert `(source address, candidates)` with `expires_at = now + 15 s`; reply to the
   source with `privRegisterAck <source ip:port>`; if a joiner is already waiting on that token,
   also send the joiner `privPeer`.
2. `privJoin`: unknown or expired token → `privReject no-such-session`. Otherwise:
   - to the joiner: `privPeer <token> <host source ip:port> <host lan> <host vpn>`
   - to the host: `privPeer <token> <joiner source ip:port> <joiner lan> <joiner vpn>`
3. Ignore any other command. Never relay to an address that is not the registered host or a joiner
   that just asked for that token — the server must not be usable as an open relay.
4. Sweep expired tokens every ~5 s.
5. Abuse limits (the protocol has no authentication): drop datagrams over 4 KiB, require a token of
   1–32 hex chars, ≤2 sessions per source IP, ≤10 joins/s per IP, cap total sessions (~10k), keep no
   player IPs in logs beyond counters.

Nothing needs to survive a restart: hosts re-register within 5 s.

## 3. Smallest server that serves it

One process, one UDP socket, one in-memory map. No database, no HTTP API, no container, no proxy.

- **Go** (recommended): ~150–200 lines — `net.ListenPacket("udp", ":20810")`, read loop, `map` behind a
  mutex, a ticker for expiry. Static binary, ~2 MB RSS, negligible CPU for the whole playerbase.
- **Rust**: ~200 lines (`tokio` or `mio`). Similar footprint, slower to iterate.
- **Python asyncio**: ~120 lines, needs the interpreter installed; fine for a pilot.
- **C++**: not worth it — the client's `rendezvous.cpp` helpers are client-side only.

One instance is enough; the rendezvous is a meeting point, not a relay for gameplay traffic.

## 4. Where to run it

- Any host with a public IPv4 and **inbound UDP/20810**. Cloudflare Workers / Freebuff Sites cannot
  do this (no inbound UDP) — do not plan around them.
- Concrete options: Hetzner CX22 (2 vCPU / 4 GB, ~€3.79/mo), Hetzner CAX11 ARM (~€3.29/mo), Oracle
  Cloud Always Free ARM (€0, more setup), or a VPS already paid for.
- One region near the playerbase is enough (EU or US-east). Latency only affects match *setup*, not
  gameplay. A second region becomes worthwhile only if joins feel slow — the client talks to one host.
- DNS: `A master.dedivison.xyz -> <ip>`, TTL 300 while rolling out.
- Ops: `systemd` unit with `Restart=always`, `ufw allow 20810/udp`, no inbound TCP. Uptime ping +
  the server's own session counter is the whole monitoring story.

## 5. Migration

No client release is needed to test:

1. Deploy the server, add the DNS record, open the port. Verify from a shell that `privRegister`
   gets a `privRegisterAck`.
2. **Two-machine test with the current build**: `set rendezvousServerIP master.dedivison.xyz` on
   both machines; host opens the match to friends; joiner punches. This exercises the real protocol
   with no rebuild.
3. Soak it: keep the dvar pointing at the new host for internal sessions; the failover warning must
   never appear.
4. **Flip the default** in `nat.cpp`: `RENDEZVOUS_DEFAULT_HOST = "master.dedivison.xyz"`, keep
   `RENDEZVOUS_BACKUP_HOST = "master.cbservers.xyz"`, rebuild, rerun `tests/rendezvous`.
5. Publish. Players on the new build register on our host; players who override still win; if our
   host is down, default users fail over to CB's with one console warning. Overrides are not failed
   over (see docs/rendezvous.md).
6. Rollback: flip the constant back and ship, or tell players
   `set rendezvousServerIP master.cbservers.xyz` — instant, no rebuild.

Interim option with zero code: a `CNAME master.dedivison.xyz -> master.cbservers.xyz` makes the name
ours while traffic still reaches CB's server. It buys naming, not independence, and adds a second
thing that can break.

## 6. Effort and cost

| item | effort | cost |
| --- | --- | --- |
| Go server, spec above | 4–8 h (150–200 LOC) | — |
| Tests: two clients, expiry, reject, abuse caps, restart | 3–4 h | — |
| Deploy: VPS, DNS, systemd, firewall | 1–2 h | €3–4/mo (or €0 on Oracle free tier) |
| Client: flip constant, rebuild, rerun harness | 15 min | — |
| Optional second region later | ~1 h | +€3–4/mo |

Not needed: database, TLS, HTTP API, CDN, container orchestration, log pipeline.

## 7. What stays unverified until a server exists

- The real punch through our own server with two machines (no amount of harness work covers it).
- Whether CB's server does anything undocumented that a stock implementation would miss. Our client
  only needs the commands above, so a faithful implementation interoperates with our build; matching
  CB's client byte-for-byte in edge cases is not guaranteed and not required.
