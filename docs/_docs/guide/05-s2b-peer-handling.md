---
title: S2b Peers (ePDG Nodes)
---

## 1. What it does
---

With two or more ePDG nodes in service at the same time, each with its own
GTP-C address and Restart Counter, a phone whose ePDG node fails, restarts or
is moved attaches again through another node, often asking for the same UE
address, while its old PDN connection still exists in the SMF, the UPF, the
PCRF and the AAA. Three SMF options, all off by default, handle that:

- `replace_cross_peer`: the old session is released after the new session's
  Gx CCR-I has succeeded, not before.
- `peer_restart_cleanup`: a new Restart Counter from an ePDG releases the
  sessions of its previous incarnation (TS 23.007 clause 17.1A.1).
- `path_failure_hold`: Echo Requests to every ePDG with sessions, and the
  release of its sessions when it stays unreachable (TS 23.007 clause 20.2.1).

Each release is local. It sends the PFCP Session Deletion, then the Gx
CCR-T (and the Gy CCR-T) and the S6b STR. It sends nothing on S2b.

Only S2b sessions are concerned: EPC sessions over GTPv2 with RAT type WLAN
and the S2b-U ePDG F-TEID. S2b peers are the GTP-C nodes that created them.
S2a sessions from a TWAN (trusted WLAN) have the same options of their own
under `smf.s2a` ([S2a](06-s2a-trusted-wlan.md)). S5/S8 and 5GC sessions,
and the SGW-C peers, keep the stock behaviour. With the three options off,
the SMF behaves as before.

## 2. Options
---

```yaml
smf:
  s2b:
    replace_cross_peer: true     # default false
    peer_restart_cleanup: true   # default false
    path_failure_hold: 60        # seconds, default 0 = no Echo Requests
    echo_interval: 60            # seconds, default 60
```

`peer_restart_cleanup` needs `smf.gtpc.restart_counter: true`, the default
([GTP-C Restart Counter](04-gtpc-restart-counter.md)). The SMF logs a warning
otherwise, and an `echo_interval` under 60 s (TS 23.007 clause 20.1) is
also warned about. When an option is on, the SMF logs the settings at start:

```
S2b peers: replace_cross_peer [true] peer_restart_cleanup [true] path_failure_hold [60 s] echo_interval [60 s]
```

## 3. Replace across ePDG nodes
---

A Create Session Request collides with an existing session when the IMSI,
APN, RAT type (WLAN) and access (S2b) match. The stock SMF dropped the old context at once.
It sent no PFCP Session Deletion, no Gx CCR-T and no S6b STR, so the UPF,
PCRF and AAA sessions stayed behind. With `replace_cross_peer`, an old
session that is established and came from another ePDG (or from the same
ePDG before its Restart Counter changed) is kept for now:

```
ePDG B            SMF                     AAA / PCRF / UPF
  | CSR (IMSI, APN, PAA = old address)
  |--------------->|  S6b AAR (new) ------>|
  |                |  Gx CCR-I (new) ----->|  address bound to the new Gx session
  |                |  old session, locally:
  |                |    PFCP Deletion (old) ---->|
  |                |    Gx CCR-T (old) ------->|  binding kept: address moved
  |                |    S6b STR (old) -------->|
  |                |  PFCP Establishment (new) ->|
  |<---------------|  Create Session Response
                      nothing to ePDG A
```

- The PCRF sees the new CCR-I for the UE address before the old CCR-T.
  The EasyCore-gOpen5GS PCRF then keeps the address binding and the Rx sessions on it.
  The P-CSCF registration of the phone is not aborted by an ASR.
- If the new session asks for the old address, it gets it. The old session's
  pool entry passes to the new session, so the address is not freed while in
  use. The UPF accepts the same address from the same SMF.
- If the new session fails before its Gx CCR-I succeeds (S6b or Gx refused,
  no UPF, error response), the old session stays as it was.
- Several attempts in a row replace the same old session once. A newer
  attempt still waiting for its authorization is dropped as before.
- A collision with a session from the same ePDG and the same Restart Counter
  keeps the stock behaviour, and so does a collision with a session that is
  not established yet.

Log lines, with IMSI and APN:

```
[<imsi>:<apn>] S2b replace: Create Session Request from [<ePDG B>], the session from [<ePDG A>] is released after the new Gx CCR-I
[<imsi>:<apn>] S2b replace: Gx CCR-I of the new session succeeded, the session from [<ePDG A>] is released locally (PFCP, Gx CCR-T, S6b STR; nothing on S2b)
UE IPv4[<address>] stays allocated to the session that took it over
```

## 4. ePDG restart
---

The SMF learns an ePDG's Restart Counter from its Echo Requests and Create
Session Requests. Echo Responses are not used. On a change, with
`peer_restart_cleanup`, it releases locally the ePDG's sessions created under
the previous value. If the message that showed the change is the Create
Session Request of a phone that still has a session from before, and
`replace_cross_peer` is on, that session is replaced as in section 3
instead.

```
GTP-C peer[<ePDG>] restarted : Restart Counter [66] -> [67]
S2b GTP-C peer [<ePDG>] restarted : [12] session(s) of its previous incarnation released locally
```

## 5. Path failure
---

With `path_failure_hold` above 0, the SMF sends an Echo Request every
`echo_interval` to each ePDG that has sessions, and stops when none are left.
Each request carries the SMF's Restart Counter. It is retransmitted like any
GTP-C request, `N3` = 3 times every `T3` = `time.message.duration` / 4
(2.5 s by default). When the last try goes unanswered, the path is down.
Anything received from the ePDG brings it back. If nothing arrives for
`path_failure_hold` seconds, the ePDG's sessions are released locally.

```
S2b GTP-C path to [<ePDG>] failed: no Echo Response after [3] tries; its sessions are released locally in [60 s] unless the peer is heard
S2b GTP-C path to [<ePDG>] restored
S2b GTP-C path to [<ePDG>] still down after [60 s] : [12] session(s) released locally
```

## 6. What the other nodes must accept
---

- **AAA (S6b)**: an STR for the old session's Session-Id that arrives after
  the AAR of the new session for the same IMSI and APN. It ends only the old
  Session-Id. It must not deregister the PGW that the new AAR registered
  towards the HSS (SWx).
- **PCRF (Gx)**: a CCR-T for a Gx session whose UE address another Gx session
  already holds. The EasyCore-gOpen5GS PCRF keeps the address binding and its Rx
  sessions.
- **The old ePDG**, if it is still alive, hears nothing. A later Delete Session
  Request from it is answered with Context Not Found.

## 7. Tests
---

`tests/non3gpp/s2b-peer-test.c` (`meson test non3gpp-s2b`) runs with
`configs/non3gpp-s2b.yaml` and two ePDG nodes. It covers a replace across
nodes with the same UE address, a path failure, an ePDG restart seen through
another phone's attach, and an ePDG restart seen through the same phone's
attach.
