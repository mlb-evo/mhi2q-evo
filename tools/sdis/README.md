# SDIS experimental COMM client

`client.py` is a runnable Python 3.10+ prototype for the P5092 COMM v5 control
plane. It supports mutually authenticated TLS, broker registration, explicit
home-agent routing, Instance/MasterControl/Audio/Media request/reply pairs,
selected callbacks, reconnect and an optional single `media.pause` attempt.
This is host code, not an Android application or a complete SDIS replacement.
Interoperability with a physical HU remains unverified.

From the repository root, inspect the template without reading credentials or
opening sockets:

```sh
python3 -m tools.sdis.client plan --config tools/sdis/client.example.json
```

The template requires reviewed routes, a confirmed HU certificate name and local
credentials before a manual `observe` run. Detailed prerequisites, command
semantics and limitations:
Client prototype.
The agent does not run against the HU or install configuration.

Modules:

- `transport.py`: bounded framing over TLS with CA/hostname verification,
  optional certificate pin and explicit legacy-X509 compatibility.
- `identity.py`: local RSA identity generation and full public trust-store review;
  refuses to overwrite existing outputs and keeps private keys outside deploy.
- `client.py`: session lifecycle, explicit routing and observation/control CLI.
- `dispatch.py`: selected reply callbacks and metadata; unsupported callbacks
  report only method ID and argument length. VIN and device ID are redacted.
- `comm.py`: COMM v5 framing and selected envelopes; no sockets.
- `broker.py`: broker v4 optional InstanceID and Agent callback codecs.
- `registration.py`: broker proxy and reverse Agent service state model.
- `request_reply.py`: one RR link on a selected connection.
- `hmisync.py`: instance allocation, media subscription/pause and scalar replies.
- `master_control.py`: subscription, lock/block and metadata constants.
- `audio.py`: subscription, tablet/front contexts and audibility observations.

Validation:

```sh
python3 -m unittest discover -s tests -p 'sdis_*_test.py'
```

50 tests pass: independent literal vectors, framing, lifecycle/error checks,
and an mTLS simulator listening only on `127.0.0.1`. The simulator uses ephemeral
ports and temporary synthetic certificates, requires OpenSSL, and exercises
TLS 1.2 with `ECDHE-RSA-AES256-SHA`. It verifies hostname/client-certificate
rejection, complete registration and cleanup, epoch invalidation, reconnect,
state gating and no replay after an uncertain pause transmission.
`tests/SdisCommFirmwareOracle.java` verifies 34 vectors through saved firmware
serializers in a network-disabled Docker runtime. Keep firmware and credentials
outside Git.

Wire evidence and oracle command:
COMM bootstrap.
Android consumers and audio limits:
Control state.

Prepared local identity, certificate findings and trust-store review:
Identity workflow.
