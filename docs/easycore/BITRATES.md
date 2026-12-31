# UE and session bitrate provisioning

Use the 20 Gbps downlink and 20 Gbps uplink profile for one synthetic subscriber on the isolated 5G SA core. UE-AMBR applies across the UE's non-GBR traffic. Session-AMBR applies to the selected session's non-GBR traffic. These values are policy ceilings. A physical speed measurement also involves the UE, radio, transport, forwarding path and traffic generator.

## Opt in on the lab core

With the synthetic subscriber already provisioned, set its UE-AMBR and one DNN session's AMBR in one database update. Set `LAB_DB_URI` to the disposable database's MongoDB URI locally. In this example the selected DNN is the first session of the first slice.

```sh
DB_URI="$LAB_DB_URI" globex5gs-dbctl ambr_speed 001010123456789 20 3 20 3 0 0
```

Arguments after the IMSI are downlink value and unit, uplink value and unit, then optional zero-based slice and session indexes. The indexes default to `0 0`. Unit codes are `0` for bps, `1` for Kbps, `2` for Mbps, `3` for Gbps, and `4` for Tbps. The command requires the selected session to exist and writes the same exact BSON int64 pair to both the UE and selected session. Use the WebUI to set different ceilings at the two levels. For a rollback, record the lab profile's previous values and restore them from the fixture or WebUI. Re-register and establish a fresh PDU session to verify the negotiated values.

In WebUI, enter `20` and select **Gbps** for both directions at the subscriber level and for the intended DNN session. The subscriber and profile API expects nested objects and both `value` and `unit` when changing a directional bitrate. Numeric input uses nonnegative whole values up to JavaScript's safe integer maximum and the scaled result must fit into a signed 64-bit integer. A scaled decimal unit such as Gbps lets the WebUI represent high rates without losing integer precision. Use the CLI or a BSON-aware provisioning tool when the stored raw value itself needs all 64 bits. Existing default subscriber and WebUI profile rates remain 1 Gbps.

## Where rates are represented

| Stage | Representation and limits |
| --- | --- |
| MongoDB and DBI | UE, session and PCC-rule MBR/GBR use `{value, unit}`. DBI accepts nonnegative int32 and int64 and compatible legacy integral double values through `2^53 - 1`. It rejects malformed types, invalid units and rates above `9,223,372,036,854,775,807` bps after scaling. See [DBI conversion](../../lib/dbi/ogs-mongoc.c) and [BSON numeric types](https://www.mongodb.com/docs/manual/reference/bson-types/). |
| UDR, UDM and PCF SBI | SBI carries decimal `BitRate` strings. EasyCore-gOpen5GS retains exact whole-bps values across conversion and accepts standard decimal fractions to bps precision. UDR exports subscribed rates, UDM supplies UE-AMBR to AMF and the session profile to SMF, and PCF policy can authorize a different session-AMBR. See [SBI codec](../../lib/sbi/conv.c), [UE subscription handler](../../src/amf/nudm-handler.c), [session subscription handler](../../src/smf/nudm-handler.c), [SMF policy handler](../../src/smf/npcf-handler.c), and [TS 29.571](https://www.etsi.org/deliver/etsi_ts/129500_129599/129571/18.05.00_60/ts_129571v180500p.pdf#page=96). |
| NGAP | AMF sends UE-AMBR to the gNB, and SMF supplies PDU Session AMBR in N2 session setup. `BitRate` is in bps. The ASN.1 root range ends at 4 Tbps, and the generated constraint checker uses that bound. Beyond-root interoperability is unverified. See [AMF NGAP builder](../../src/amf/ngap-build.c), [SMF NGAP builder](../../src/smf/ngap-build.c), and [TS 38.413 §9.3.1.4](https://www.etsi.org/deliver/etsi_ts/138400_138499/138413/19.02.00_60/ts_138413v190200p.pdf#page=240). |
| 5GS NAS | SMF sends Session-AMBR to the UE in the PDU Session Establishment Accept. Each direction uses a unit and an unsigned 16-bit multiplier. The encoder uses the closest representable rate at or below the configured rate. Standard decimal unit transitions preserve exact 20 Gbps and other whole Gbps in the regression matrix. See [SMF NAS builder](../../src/smf/gsm-build.c), [NAS bitrate codec](../../lib/nas/common/types.c), and [TS 24.501 §9.11.4.14](https://www.etsi.org/deliver/etsi_ts/124500_124599/124501/18.11.01_60/ts_124501v181101p.pdf#page=1020). |
| N4 PFCP | SMF populates default-flow QER MBR from authorized session-AMBR. The QER MBR/GBR wire fields are 40-bit Kbps values. The codec rounds up fractional Kbps and caps values above the field's binary capacity at `1,099,511,627,775` Kbps. This is a field limit, and the applicable protocol and operator limits can be lower. See [SMF policy handler](../../src/smf/npcf-handler.c), [PFCP codec](../../lib/pfcp/types.c), and [TS 29.244 §8.2.8–9](https://www.etsi.org/deliver/etsi_ts/129200_129299/129244/15.03.00_60/ts_129244v150300p.pdf#page=136). |
| LTE/EPC | S1AP UE-AMBR carries bps and is capped at the LTE 10 Gbps wire limit. EPC GTP APN-AMBR input values in Kbps are widened before converting to bps. Higher-rate provisioning in this guide targets 5G SA. See [MME S1AP builder](../../src/mme/s1ap-build.c), [GTPv2 SMF handler](../../src/smf/s5c-handler.c), and [TS 36.413 §9.2.1.19–20](https://www.etsi.org/deliver/etsi_ts/136400_136499/136413/18.02.00_60/ts_136413v180200p.pdf#page=169). |

## Regression checks

The bitrate unit test exercises NGAP APER, NAS Session-AMBR, PFCP bitrate fields, SBI strings and BSON parsing. It checks 1, 2, 5, 6, 10, 20 and 25 Gbps, both common 32-bit boundaries, and the 4 Tbps NGAP root endpoint. NGAP and SBI preserve exact bps. NAS floors `2,147,483,647` to `2,147,456,000` bps and `4,294,967,295` to `4,294,912,000` bps. PFCP encodes those rates as `2,147,484` and `4,294,968` Kbps respectively. Overflow tests cover the storage and codec limits.

```sh
meson test -C "$BUILD_DIR" --print-errorlogs unit
(cd webui && node server/bitrate.test.js)
bash docs/easycore/run-baseline-tests.sh "$BUILD_DIR" "$MONGOD" "$LOG_DIR" registration
```

The registration suite includes `ambr-20gbps-test`. It creates a dedicated synthetic IPv4v6 subscriber with 20 Gbps stored as BSON int64 bps for each direction. The case checks both directions of UE-AMBR over NGAP and Session-AMBR over NGAP and NAS, then verifies IPv4 and IPv6 traffic. Test under the isolated [lab procedure](TESTING.md). The native UPF decodes and stores the QER MBR/GBR fields in its PFCP context. The inherited forwarding path lacks a per-QER bitrate shaper. Measuring rate enforcement and available throughput requires an enforcing datapath and separate load testing. [PFCP QER handler](../../lib/pfcp/handler.c)

On the Ubuntu 22.04 WSL2 debug build, the bitrate unit cases and EPC attach passed. Valgrind reported zero errors and zero definitely lost bytes in the focused bitrate suite. Stock registration reproduced the known initial SCTP connection refusal. With the same AMF readiness diagnostic used in Phase 0.6, the IPv4v6, IPv4, IPv6 and 20/20 Gbps cases passed in 31.11 seconds. A live PFCP decode inside the same namespace observed `20,000,000` Kbps in each direction of the QER MBR on UDP port 8805. WebUI model tests and Subscriber/Profile API requests passed fixture checks, and a disposable MongoDB test confirmed the CLI writes and its rejection of invalid inputs. [Phase 0.6 registration baseline](PHASE-0.6.md)
