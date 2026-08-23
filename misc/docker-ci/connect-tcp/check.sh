#!/bin/sh
set -eu

root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
compose_file=$root/misc/docker-ci/connect-tcp/compose.yaml
project=h2o-connect-tcp
gate=${CONNECT_TCP_GATE:-sh misc/docker-ci/connect-tcp/check.sh}
artifact_dir=${CONNECT_TCP_ARTIFACT_DIR:-}
if [ -z "$artifact_dir" ]; then
    artifact_dir=$(mktemp -d)
fi
mkdir -p "$artifact_dir"
log=$artifact_dir/pr1-docker.log
result=$artifact_dir/pr1-docker-result.json
started=$(date +%s)

cleanup()
{
    docker compose -p "$project" -f "$compose_file" down --volumes --remove-orphans >>"$log" 2>&1 || true
}
trap cleanup EXIT HUP INT TERM

: >"$log"
docker compose -p "$project" -f "$compose_file" down --volumes --remove-orphans >>"$log" 2>&1 || true
docker compose -p "$project" -f "$compose_file" config --quiet
docker compose -p "$project" -f "$compose_file" build --pull >>"$log" 2>&1
docker compose -p "$project" -f "$compose_file" up --detach --wait >>"$log" 2>&1

containers=$(docker compose -p "$project" -f "$compose_file" ps --quiet)
[ "$(printf '%s\n' "$containers" | sed '/^$/d' | wc -l)" -eq 3 ]

for container in $containers; do
    [ "$(docker inspect --format '{{.Config.User}}' "$container")" != "" ]
    [ "$(docker inspect --format '{{.Config.User}}' "$container")" != "0" ]
    [ "$(docker inspect --format '{{.HostConfig.ReadonlyRootfs}}' "$container")" = "true" ]
    docker inspect --format '{{json .HostConfig.CapDrop}}' "$container" | grep -q 'ALL'
    docker inspect --format '{{json .HostConfig.SecurityOpt}}' "$container" | grep -q 'no-new-privileges:true'
    docker inspect --format '{{json .HostConfig.Tmpfs}}' "$container" | grep -q '"/tmp"'
    [ "$(docker inspect --format '{{.HostConfig.Memory}}' "$container")" -gt 0 ]
    [ "$(docker inspect --format '{{.HostConfig.NanoCpus}}' "$container")" -gt 0 ]
    [ "$(docker inspect --format '{{.HostConfig.PidsLimit}}' "$container")" -gt 0 ]
    [ "$(docker inspect --format '{{.State.Health.Status}}' "$container")" = "healthy" ]
    [ "$(docker inspect --format '{{len .NetworkSettings.Ports}}' "$container")" -eq 0 ]
done

networks=$(docker network ls --quiet --filter "label=com.docker.compose.project=$project")
[ "$(printf '%s\n' "$networks" | sed '/^$/d' | wc -l)" -eq 2 ]
for network in $networks; do
    [ "$(docker network inspect --format '{{.Internal}}' "$network")" = "true" ]
done

client=$(docker compose -p "$project" -f "$compose_file" ps --quiet client)
proxy=$(docker compose -p "$project" -f "$compose_file" ps --quiet proxy)
resource=$(docker compose -p "$project" -f "$compose_file" ps --quiet mock-tcp-private-resource)
[ "$(docker inspect --format '{{len .NetworkSettings.Networks}}' "$client")" -eq 1 ]
[ "$(docker inspect --format '{{len .NetworkSettings.Networks}}' "$proxy")" -eq 2 ]
[ "$(docker inspect --format '{{len .NetworkSettings.Networks}}' "$resource")" -eq 1 ]

client_log=$artifact_dir/pr1-docker-client.log
if docker compose -p "$project" -f "$compose_file" exec --no-TTY client python3 /opt/connect-tcp/run-tests.py >"$client_log" 2>&1; then
    cat "$client_log" | tee -a "$log"
else
    cat "$client_log" | tee -a "$log"
    exit 1
fi

finished=$(date +%s)
commit=$(git -C "$root" rev-parse HEAD)
client_digest=$(docker image inspect --format '{{.Id}}' h2o-connect-tcp-client:local)
proxy_digest=$(docker image inspect --format '{{.Id}}' h2o-connect-tcp-proxy:local)
resource_digest=$(docker image inspect --format '{{.Id}}' h2o-connect-tcp-resource:local)
duration=$((finished - started))
cat >"$result" <<EOF
{"commit":"$commit","gate":"$gate","duration_seconds":$duration,"result":"pass","images":{"client":"$client_digest","proxy":"$proxy_digest","mock-tcp-private-resource":"$resource_digest"}}
EOF

echo "CONNECT-TCP Docker gate passed; evidence: $result"
