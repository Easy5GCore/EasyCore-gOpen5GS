---
title: S2a (Trusted WLAN, TWAN)
---

## 1. What it does
---

A TWAN (trusted WLAN access network, for Hotspot 2.0 a TWAG) reaches the
PGW over GTP-based S2a (TS 23.402 clause 16, TS 29.274). The SMF accepts its
Create Session Request next to the ePDG's (S2b). Both send RAT type WLAN.
The SMF tells them apart by the user plane F-TEID in the bearer context
(TS 29.274 Table 7.2.1-2):

| Bearer context F-TEID | Instance | Interface type | Access |
|---|---|---|---|
| S2b-U ePDG F-TEID | 5 | 31 (S2b-U ePDG GTP-U) | S2b, as before |
| S2a-U TWAN F-TEID | 6 | 34 (S2a TWAN GTP-U) | S2a |

A request with both is S2b. A request with neither is refused as before,
as an S2b request without its F-TEID. The S2b path does not change: its
Create Session Response is byte for byte the same (`tests/unit`
`smf-unit`).

An S2a session goes through the same steps as an S2b session: S6b AAR,
Gx CCR-I (and Gy), PFCP establishment with the downlink FAR towards the
TWAN's GTP-U F-TEID, Delete Session, Delete Bearer, and the S6b STR and
Gx CCR-T at the end.

## 2. Create Session Response
---

| IE | Instance | S2b | S2a |
|---|---|---|---|
| PGW control plane F-TEID | 1 | type 32 (S2b PGW GTP-C) | type 36 (S2a PGW GTP-C) |
| Bearer Context Created: PGW user plane F-TEID | S2b 4, S2a 5 | type 33 (S2b-U PGW GTP-U) | type 37 (S2a-U PGW GTP-U) |
| Trusted WLAN IPv4 Parameters | 0 | never | transparent single-connection mode, IPv4 |
| PCO, APCO, ePCO | 0 | answered | answered alike |

Instances and types are those of TS 29.274 Tables 7.2.2-1, 7.2.2-2 and
8.22-1. A Create Bearer Request carries the S2a-U PGW F-TEID at instance 5
(Table 7.2.3-2). The SMF reads the S2a-U TWAN and PGW F-TEIDs of a Create
Bearer Response at instances 10 and 11 (Table 7.2.4-2).

PCO are optional on S2a. When the request has PCO or APCO (for example a
DNS or P-CSCF address request), the SMF answers them as on S2b.

## 3. Transparent single-connection mode
---

A request without the Trusted WLAN Mode Indication (TS 29.274 8.105) uses
the transparent single-connection mode (Table 7.2.1-1). The UE knows
nothing of the PDN connection: it gets its address from the TWAN by DHCP.
The SMF then adds the Trusted WLAN IPv4 Parameters (8.97) to the response:
the prefix length and the default router of the UE's IPv4 subnet, from
`smf.session` (`subnet` and `gateway`). A subnet without `gateway` gives
no default router, so the IE is left out. In single-connection and
multi-connection modes the UE talks WLCP to the TWAN and the IE is not
sent.

```
[<imsi>:<apn>] S2a trusted WLAN, transparent single-connection mode
```

## 4. Next to the UE's other PDN connections
---

- **S2b and S2a.** One UE can hold an S2b session through an ePDG and an
  S2a session through a TWAN for the same APN. A Create Session Request
  replaces only a session of its own access: an S2a request never removes
  an S2b session, and the other way round, with or without
  `replace_cross_peer`.
- **E-UTRAN.** After an S2b attach the SMF deactivates the UE's E-UTRAN
  session for the same APN (handover to WLAN). An S2a session does that
  only with the Handover Indication (TS 29.274 8.12). Without it the S2a
  session is a PDN connection of its own, and the phone keeps its LTE data.
- **Back to E-UTRAN.** The SMF looks for the WLAN session to hand back
  among the S2b sessions first, then the S2a sessions.

## 5. S6b and Gx
---

The S6b AAR and STR are those of S2b. The Gx CCR carries RAT-Type WLAN and
IP-CAN-Type Non-3GPP-EPS as on S2b, and AN-Trusted `TRUSTED` (0) instead
of `UNTRUSTED` (1).

The SMF's `/pdu-info` reports `"access": "S2a"` or `"access": "S2b"` for
WLAN sessions.

Before the TWAG's session, the UE authenticates on STa with EAP-AKA'. The
AAA asks the HSS for the vector with an SWx Multimedia-Auth-Request with
the scheme `EAP-AKA'` and the access network identity (TS 24.302, `WLAN`
for a trusted WLAN) in the ANID AVP, or in SIP-Authentication-Context. The
HSS sets the AMF separation bit and answers CK' and IK' (TS 33.402 Annex
A.2) in Confidentiality-Key and Integrity-Key. Without an access network
identity it answers DIAMETER_MISSING_AVP (5005) with an Error-Message.

## 6. Releases and bearers towards the TWAN
---

What the SMF sends to the TWAN on S2a:

| Message | When | If the TWAN never answers |
|---|---|---|
| Delete Session Response | answer to the TWAN's Delete Session Request | - |
| Delete Bearer Request, Linked EBI (whole PDN connection) | handover to E-UTRAN (Handover Indication on S5/S8), GTP-U Error Indication from the TWAN on the default bearer, UPF restart | after the GTP-C retries the session is released locally: PFCP deletion, Gx CCR-T, S6b STR |
| Delete Bearer Request, EPS Bearer ID (dedicated bearer) | Gx Charging-Rule-Remove (for example at the end of an Rx session), GTP-U Error Indication on that bearer | the bearer is removed from the UPF |
| Create Bearer Request | Gx Charging-Rule-Install (PCC rule, Rx) | the bearer is removed from the UPF; the PDN connection stays on its default bearer. The PCRF is not told. |
| Update Bearer Request | Gx QoS change of a bearer | logged only |

The retries are `N3` = 3 every `T3` = `time.message.duration` / 4
(2.5 s by default): the SMF gives up about 7.5 s after the first request.

```
[<imsi>] No Delete Bearer Response
[<imsi>] No Create Bearer Response
```

Releases under `smf.s2a` (replace, TWAN restart, path failure) send
nothing on S2a.

The APN-AMBR of the Create Session Request is only a starting value: the
PCRF's APN-AMBR from the Gx CCA replaces it, goes back in the Create Session
Response and sets the session QER at the UPF. A request with an APN-AMBR of
0 and no APN-AMBR from the PCRF gets no QER, so no rate limit. The PDN Type
IE is not read (the PAA gives the PDN type), and the Serving Network is
taken as given, without checks beyond its length.

## 7. TWAN peers
---

`smf.s2a` takes the options of `smf.s2b`
([S2b Peers](05-s2b-peer-handling.md)), all off by default, and applies
them to S2a sessions and TWAN nodes only:

```yaml
smf:
  s2a:
    replace_cross_peer: true     # default false
    peer_restart_cleanup: true   # default false
    path_failure_hold: 60        # seconds, default 0 = no Echo Requests
    echo_interval: 60            # seconds, default 60
```

```
S2a peers: replace_cross_peer [true] peer_restart_cleanup [true] path_failure_hold [60 s] echo_interval [60 s]
S2a GTP-C peer [<TWAN>] restarted : [3] session(s) of its previous incarnation released locally
S2a GTP-C path to [<TWAN>] still down after [60 s] : [3] session(s) released locally
```

A TWAN's restart or path failure releases only its S2a sessions. An ePDG's
releases only its S2b sessions.

## 8. What the TWAN must send
---

TS 29.274 Table 7.2.1-1 and 7.2.1-2, as the SMF reads them:

- Sender F-TEID for Control Plane, type 35 (S2a TWAN GTP-C).
- Bearer context: EBI and the S2a-U TWAN F-TEID at instance 6, type 34.
- Recovery: the TWAN's real Restart Counter (TS 23.007), in its first
  request and in Echo messages. A constant counter hides its restarts.
- Bearer QoS with an ARP priority level from 1 to 15.
- No PDN Type IE: it is never sent on S2a (Table 7.2.1-1, NOTE 1).
- TWAN Identifier (8.100) on an initial attach. The SMF logs its SSID and
  BSSID when present.
- A PGW-initiated release is a Delete Bearer Request with the Linked EBI
  (TS 29.274 7.2.9.2), which the TWAN answers.

## 9. Tests
---

- `tests/unit/smf-s2a-test.c` (`meson test smf-unit`), no database: the
  access of a Create Session Request, including the exact frame of a TWAG,
  the S2a Create Session Response IE by IE, and the S2b Create Session
  Response compared byte by byte with the one the SMF built before S2a.
- `tests/non3gpp/s2a-test.c` (`meson test non3gpp-s2a`) runs with
  `configs/non3gpp-s2a.yaml`, `smf.s2b` and `smf.s2a` on. A TWAN sends a
  TWAG's Create Session Request and Delete Session Request
  (`tests/non3gpp/twag-frame.h`). It covers the attach and its response
  IEs, a ping through the TWAN's GTP-U F-TEID, the detach, an S2b and an S2a
  session of one UE for one APN in both orders, a TWAN restart and a TWAN
  path failure next to an ePDG session that stays, a Delete Bearer Request
  and a Create Bearer Request the TWAN never answers.
