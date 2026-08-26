# CONNECT-TCP Docker test ecosystem

This lifecycle runs exactly three non-root containers representing the three
network-isolation roles: `client`, `proxy`, and `mock-private-resource`. The
private resource container exposes independent raw TCP and UDP test services;
it is one isolated resource role, not a TCP-only service. The client and
resource do not share a network. H2O is the only container attached to both
internal Docker networks, and no container publishes a host port.

The mock resource listens for TCP on port 9443 and for UDP on port 9444. Its
TCP service provides deterministic health, echo, reply-after-FIN,
server-half-close, RST, stall, large-stream, and prior-session
byte-count/SHA-256 query modes. Its UDP service echoes each datagram. The
container health check verifies both listeners before the proxy and client
tests begin.

Run the gate from the repository root:

```sh
make -f misc/docker-ci/check.mk check-connect-tcp-docker
```

Set `CONNECT_TCP_ARTIFACT_DIR` to retain the build log and the JSON result containing the source commit, exact gate, duration, result, and image content digests. The runtime uses read-only root filesystems, tmpfs scratch space, dropped capabilities, `no-new-privileges`, health checks, and resource limits. All three build targets use the digest-pinned H2O Ubuntu 24.04 CI image.

The suite exercises these distinct paths:

- Classic TCP CONNECT over cleartext HTTP/1, HTTP/1 over TLS, HTTP/2 over TLS,
  and HTTP/3 over QUIC. Coverage includes client FIN followed by a resource
  response, resource half-close, resource RST, and target-side byte-count and
  SHA-256 verification.
- Concurrent 2 MiB TCP uploads and downloads over HTTP/2/TLS and HTTP/3/QUIC.
  These cases verify data integrity in both directions and confirm that a
  client half-close does not discard the resource's remaining response.
- CONNECT-UDP over HTTP/2 stream Capsules using 2,048-byte and 60,000-byte UDP
  datagrams. Both exceed the 1,500-byte Docker-network MTU; the 60,000-byte
  case also exercises a datagram far larger than a typical path MTU.
- CONNECT-UDP over HTTP/3 QUIC DATAGRAM using a 1,200-byte datagram within the
  negotiated QUIC DATAGRAM limit.
- CONNECT-UDP over reliable HTTP/3 stream Capsules using a 60,000-byte UDP
  datagram after disabling QUIC DATAGRAM negotiation. This is intentionally a
  stream-Capsule test: QUIC DATAGRAM frames are unreliable, cannot be
  fragmented, and are limited by the path maximum datagram size.
- Network isolation for both resource protocols. The client must fail to
  resolve and directly reach the private resource, while the proxy must
  resolve it and reach both the TCP and UDP listeners.

This pull request uses classic CONNECT for TCP lifecycle coverage and
CONNECT-UDP for Capsule regression coverage. The same isolated topology and
TCP resource modes are intended to drive CONNECT-TCP Capsule tests when that
handler is added separately.
