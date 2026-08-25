#!/bin/sh
set -eu

root=$(CDPATH= cd -- "$(dirname "$0")/../../.." && pwd)
compose_file=$root/misc/docker-ci/connect-tcp/compose.yaml
project=${CONNECT_TCP_PROJECT:-h2o-connect-tcp-$$}
generated_images=
if [ -z "${CONNECT_TCP_CLIENT_IMAGE:-}" ]; then
    CONNECT_TCP_CLIENT_IMAGE=$project-client:local
    generated_images="$generated_images $CONNECT_TCP_CLIENT_IMAGE"
fi
if [ -z "${CONNECT_TCP_PROXY_IMAGE:-}" ]; then
    CONNECT_TCP_PROXY_IMAGE=$project-proxy:local
    generated_images="$generated_images $CONNECT_TCP_PROXY_IMAGE"
fi
if [ -z "${CONNECT_TCP_RESOURCE_IMAGE:-}" ]; then
    CONNECT_TCP_RESOURCE_IMAGE=$project-resource:local
    generated_images="$generated_images $CONNECT_TCP_RESOURCE_IMAGE"
fi
export CONNECT_TCP_CLIENT_IMAGE CONNECT_TCP_PROXY_IMAGE CONNECT_TCP_RESOURCE_IMAGE
gate=${CONNECT_TCP_GATE:-sh misc/docker-ci/connect-tcp/check.sh}
artifact_dir=${CONNECT_TCP_ARTIFACT_DIR:-}
if [ -z "$artifact_dir" ]; then
    artifact_dir=$(mktemp -d)
fi
mkdir -p "$artifact_dir"
log=$artifact_dir/connect-tcp-docker.log
result=$artifact_dir/connect-tcp-docker-result.json
started=$(date +%s)
lock_path=${CONNECT_TCP_LOCK_PATH:-${TMPDIR:-/tmp}/h2o-connect-tcp-fixed-subnets.lock}

case "$lock_path" in
    /*) ;;
    *) echo "CONNECT_TCP_LOCK_PATH must be an absolute path: $lock_path" >&2; exit 2 ;;
esac
if ! command -v flock >/dev/null 2>&1; then
    echo "CONNECT-TCP Docker gate requires flock to serialize its fixed subnets" >&2
    exit 2
fi
mkdir -p "$(dirname "$lock_path")"
exec 9>"$lock_path"
flock -x 9

cleanup()
{
    cleanup_status=0
    docker compose -p "$project" -f "$compose_file" down --volumes --remove-orphans >>"$log" 2>&1 || cleanup_status=1
    for image in $generated_images; do
        if docker image inspect "$image" >/dev/null 2>&1; then
            docker image rm "$image" >>"$log" 2>&1 || cleanup_status=1
        fi
    done
    return "$cleanup_status"
}

image_id()
{
    if digest=$(docker image inspect --format '{{.Id}}' "$1" 2>/dev/null); then
        printf '%s' "$digest"
    else
        printf 'unavailable'
    fi
}

json_escape()
{
    printf '%s' "$1" | awk 'BEGIN { ORS = "" } { if (NR != 1) printf "\\n"; gsub(/\\/, "\\\\"); gsub(/"/, "\\\""); gsub(/\r/, "\\r"); gsub(/\t/, "\\t"); printf "%s", $0 }'
}

record_result()
{
    status=$?
    trap - EXIT HUP INT TERM
    commit=$(git -C "$root" rev-parse HEAD 2>/dev/null || printf 'unavailable')
    client_digest=$(image_id "$CONNECT_TCP_CLIENT_IMAGE")
    proxy_digest=$(image_id "$CONNECT_TCP_PROXY_IMAGE")
    resource_digest=$(image_id "$CONNECT_TCP_RESOURCE_IMAGE")
    cleanup_status=0
    cleanup || cleanup_status=$?
    if [ "$status" -eq 0 ] && [ "$cleanup_status" -ne 0 ]; then
        status=$cleanup_status
    fi
    finished=$(date +%s)
    duration=$((finished - started))
    if [ "$status" -eq 0 ]; then
        outcome=pass
    else
        outcome=fail
    fi
    printf '{"commit":"%s","gate":"%s","duration_seconds":%s,"result":"%s","images":{"client":"%s","proxy":"%s","mock-tcp-private-resource":"%s"}}\n' \
        "$(json_escape "$commit")" "$(json_escape "$gate")" "$duration" "$outcome" "$(json_escape "$client_digest")" \
        "$(json_escape "$proxy_digest")" "$(json_escape "$resource_digest")" >"$result"
    if [ "$status" -eq 0 ]; then
        echo "CONNECT-TCP Docker gate passed; evidence: $result"
    else
        echo "CONNECT-TCP Docker gate failed; evidence: $result" >&2
    fi
    exit "$status"
}

trap record_result EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

case "$project" in
    [a-z0-9]*) ;;
    *) echo "invalid Compose project name: $project" >&2; exit 2 ;;
esac
case "$project" in
    *[!a-z0-9_-]*) echo "invalid Compose project name: $project" >&2; exit 2 ;;
esac

if ! git -C "$root" rev-parse --verify HEAD >/dev/null 2>&1; then
    echo "CONNECT-TCP Docker gate requires a Git checkout" >&2
    exit 2
fi
dirty=$(git -C "$root" status --porcelain --untracked-files=all --ignore-submodules=none)
if [ -n "$dirty" ]; then
    echo "CONNECT-TCP Docker gate requires a clean working tree" >&2
    printf '%s\n' "$dirty" >&2
    exit 2
fi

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
    [ "$(docker inspect --format '{{.Config.User}}' "$container")" != "root" ]
    [ "$(docker exec "$container" id -u)" -ne 0 ]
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
    [ "$(docker network inspect --format '{{index .Options "com.docker.network.driver.mtu"}}' "$network")" = "1500" ]
done

client=$(docker compose -p "$project" -f "$compose_file" ps --quiet client)
proxy=$(docker compose -p "$project" -f "$compose_file" ps --quiet proxy)
resource=$(docker compose -p "$project" -f "$compose_file" ps --quiet mock-tcp-private-resource)
[ "$(docker inspect --format '{{len .NetworkSettings.Networks}}' "$client")" -eq 1 ]
[ "$(docker inspect --format '{{len .NetworkSettings.Networks}}' "$proxy")" -eq 2 ]
[ "$(docker inspect --format '{{len .NetworkSettings.Networks}}' "$resource")" -eq 1 ]

client_log=$artifact_dir/connect-tcp-docker-client.log
if docker compose -p "$project" -f "$compose_file" exec --no-TTY client python3 /opt/connect-tcp/run-tests.py >"$client_log" 2>&1; then
    cat "$client_log" | tee -a "$log"
else
    cat "$client_log" | tee -a "$log"
    exit 1
fi
