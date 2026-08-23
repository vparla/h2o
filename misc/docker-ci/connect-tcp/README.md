# CONNECT-TCP Docker test ecosystem

This lifecycle runs the test client, H2O proxy, and private TCP resource as exactly three non-root containers. The client and resource do not share a network. H2O is the only container attached to both internal Docker networks, and no container publishes a host port.

Run the gate from the repository root:

```sh
make -f misc/docker-ci/check.mk check-connect-tcp-docker
```

Set `CONNECT_TCP_ARTIFACT_DIR` to retain the build log and the JSON result containing the source commit, exact gate, duration, result, and image content digests. The runtime uses read-only root filesystems, tmpfs scratch space, dropped capabilities, `no-new-privileges`, health checks, and resource limits. All three build targets use the digest-pinned H2O Ubuntu 24.04 CI image.

The initial PR exercises classic CONNECT over HTTP/1, HTTP/2, and HTTP/3, including a client FIN followed by a resource response. Later CONNECT-TCP PRs reuse the same topology and resource modes. The mock resource implements health, echo, reply-after-FIN, server-half-close, RST, stall, deterministic large streams, and prior-session byte-count/hash queries.
