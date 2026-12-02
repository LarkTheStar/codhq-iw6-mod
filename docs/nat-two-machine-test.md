# Private-match punch test (two machines)

The hole-punch is the one part of the NAT work that cannot be tested on a single box: it needs two
retail clients, two machines and two Steam accounts. `tests/rendezvous` proves everything up to the
datagram; this document is how you prove the rest, and what counts as proof.

## What you need

- **Two PCs** with the retail game (TU14) and this client installed, each launched through the setup
  utility (or a manually installed `iw6x` + loader).
- **Two Steam accounts** signed in — one instance per machine.
- Both machines able to reach the rendezvous: UDP outbound to `master.cbservers.xyz:20810`
  (override with `rendezvousServerIP` / `rendezvousServerPort` if you run your own).
- Both machines able to send UDP to each other's game port (`net_port`, default 27016). A VPN
  (Radmin/Hamachi) or a port-forward makes this reliable; without either, a punch is attempted.
- **Not** a mobile hotspot on either side: symmetric NAT is the documented failure case.

## If you only have one machine

Half of this can be checked today, and it is worth doing before the second PC exists:

1. Update the client and confirm it reports `v0.0.2-codhq.3`. Both machines must end up on the same
   build — the punch code differs from the earlier release, so a mixed pair proves nothing.
2. Play one normal online match and join a public lobby from the server browser. The NAT changes
   must not break ordinary online play.
3. Start a private match, get in-game, run `nat_host`. It must print the token, and it must **not**
   print `[nat] could not resolve rendezvous server` or `[nat] … does not resolve; using …` — those
   two would mean the new default host is not resolving and registration never reached the server.
4. Do **not** expect `[nat] host path open to …` yet. The host only punches once a joiner's request
   arrives, so on a single machine the sequence stops after the token line. That is correct, not a
   failure.
5. Keep that token and the DebugView log: it is the host half of the run below, and it already
   proves the rendezvous lookup, registration and endpoint advertisement happened.

## Capturing the console

The client has no log file. Every console line also goes to `OutputDebugStringA`
(`console.cpp`), so:

1. Run [DebugView](https://learn.microsoft.com/sysinternals/downloads/debugview) **as administrator**
   on **both** machines, with *Capture → Capture Win32* enabled.
2. Or just read the in-game console (`~`), which shows the same lines.

Filter the output for `[nat]` and copy both sides afterwards.

## Procedure

1. **Host (machine A):** launch, join or start a private match, get in-game (the toggle only works
   while a listen server is actually running — not in the frontend menu).
2. Open the match to friends, either:
   - the private-match lobby's match setting with `nat_autoOpen` enabled, or
   - the console command `nat_host`.
3. Note the token the host prints (16 hex characters).
4. **Joiner (machine B):** launch, reach the main menu, open the console and run
   `nat_join <token>`.
5. If the punch lands, the joiner is connected into the match. A Discord invite or an in-client
   friends join does the same thing through the launcher transport, but `nat_join` is the smallest
   path and the one to use first.

## Expected lines (these are the proof)

Host side, in order:

```
[nat] match is now OPEN to friends
[nat] opened private match to friends, token=8f3c1d9a2b7e4c50
[nat] host path open to 203.0.113.7:27016
```

Joiner side, in order:

```
[nat] joining token=8f3c1d9a2b7e4c50 (fallback=192.168.1.50:27016)
[nat] direct path open to 203.0.113.7:27016
[nat] connecting to 203.0.113.7:27016
```

**Pass =** host prints `host path open to`, joiner prints `direct path open to` *and* `connecting to`,
and the joiner actually loads into the match. Anything less is not a pass, even if the game connects
some other way (fallback, VPN or a stale direct path).

## Failure shapes, and what each means

| line | meaning |
| --- | --- |
| `[nat] could not resolve rendezvous server` | DNS/host problem or offline; the rendezvous is unreachable. Direct/LAN/VPN still work. |
| `[nat] privReject: <reason>` | The rendezvous answered but has no session for that token (expired, wrong token, or the host closed). |
| `[nat] join failed for token=… (no direct path)` + popup | Rendezvous worked, candidates were exchanged, but no punch landed (symmetric NAT / hotspot). Try Radmin or a port-forward. |
| `[nat] no direct path; trying fallback <ip:port>` | Punch failed, so it connected via the host's advertised endpoint (port-forward/VPN/LAN). Useful, but it is **not** proof of a punch. |
| `[nat] … answered with our own xuid (hairpin to our own port); resuming punch` | Same-NAT hairpin; normal when both clients share a public IP, and the punch resumes automatically. |
| `[nat] ignoring own-address candidate <ip:port>` | Candidate filtering working as intended (own LAN/VPN address). |
| `[nat] ignoring punchAck from own address …` | Late self-ack filtered after the rendezvous reflected our endpoint. |

## Also worth recording

- The rendezvous used: default `master.cbservers.xyz:20810`, unless a `rendezvousServerIP` override
  was set. If ours is ever the default and it is down, expect
  `[nat] <ours> does not resolve; using master.cbservers.xyz for private matches` exactly once.
- `net_port` on both sides, and whether either machine is behind CGNAT/hotspot.
- Whether a port-forward or Radmin was active.

Paste both consoles (just the `[nat]` lines) and they can be compared line by line; the first missing
line identifies the stage that failed: registration → join → candidate exchange → punch → connect.
