# syntax=docker/dockerfile:1@sha256:ecfaec9ed6d810b56388c508f4121597bfbba70d41a6dfeee4d8cad5f295fc32

ARG H2O_CI_IMAGE=h2oserver/h2o-ci:ubuntu2404@sha256:13003c769b08aebdaf37d88c6d57a979cd9e8cad22f0655e094de1471d8d5515

FROM ${H2O_CI_IMAGE} AS builder
COPY --chown=ci:ci . /src
WORKDIR /src
RUN sh misc/docker-ci/connect-tcp/materialize-symlinks.sh \
    && cmake -S /src -B /home/ci/connect-tcp-build -DCMAKE_BUILD_TYPE=RelWithDebInfo -DWITH_IO_URING=OFF \
    && cmake --build /home/ci/connect-tcp-build --target h2o h2o-httpclient --parallel 6

FROM ${H2O_CI_IMAGE} AS proxy
COPY --from=builder /home/ci/connect-tcp-build/h2o /opt/connect-tcp/h2o
COPY misc/docker-ci/connect-tcp/h2o.conf /opt/connect-tcp/h2o.conf
COPY examples/h2o/server.crt /opt/connect-tcp/tls/server.crt
COPY examples/h2o/server.key /opt/connect-tcp/tls/server.key
USER ci
CMD ["/opt/connect-tcp/h2o", "-c", "/opt/connect-tcp/h2o.conf"]

FROM ${H2O_CI_IMAGE} AS client
COPY --from=builder /home/ci/connect-tcp-build/h2o-httpclient /opt/connect-tcp/h2o-httpclient
COPY misc/docker-ci/connect-tcp/run-tests.py /opt/connect-tcp/run-tests.py
USER ci
CMD ["python3", "-c", "import time; time.sleep(86400)"]

FROM ${H2O_CI_IMAGE} AS resource
COPY misc/docker-ci/connect-tcp/mock-resource.py /opt/connect-tcp/mock-resource.py
USER ci
CMD ["python3", "/opt/connect-tcp/mock-resource.py", "--listen", "0.0.0.0", "--port", "9443"]
