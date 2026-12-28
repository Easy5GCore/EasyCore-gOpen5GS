---
title: GTP-C Restart Counter
---

## 1. What it does
---

The MME, SGW-C and SMF each keep a GTP-C Restart Counter (3GPP TS 23.007
Annex A). It is sent in the Recovery IE of every GTPv2 Echo Request and Echo
Response, of the GTPv1-C Echo Response, and of the first Create Session
Request/Response towards a peer. A peer that sees the value change knows the
node restarted and lost its state. This matters for failover: a standby that
starts with the same addresses but empty state is only noticed by peers (for
example an ePDG on S2b) if its counter differs.

The receiving side stores the peer's last counter and logs a change at WARN.
The MME and SGW-C release nothing. The SMF releases the sessions of a
restarted ePDG when `smf.s2b.peer_restart_cleanup` is set
([S2b Peers](05-s2b-peer-handling.md)).

## 2. Options
---

```yaml
mme:            # or sgwc / smf
  gtpc:
    restart_counter: true        # default; false = stock behaviour
    restart_counter_file: /var/lib/open5gs/mme-gtpc-restart-counter
```

The default file is `/var/lib/open5gs/<nf>-gtpc-restart-counter`. The
directory is created if missing.

## 3. State file format
---

Plain decimal text, 0 to 255, followed by a newline (for example `17`).
At every start the NF reads it, adds 1 (mod 256) and writes it back (temporary
file, fsync, rename, directory fsync) before the GTP-C sockets open. A missing,
non-numeric or out-of-range file starts from the clock. If the value was read
but cannot be written back, the counter is the loaded value + 1 + (start time
& 0x7f), and an error is logged. The NF never fails to start.

External writers are supported: an HA controller may rewrite the file before
starting the NFs, for example with the peer node's last value + 32 (mod 256).
The NF's own +1 at start then makes the counter fresh across the pair.
