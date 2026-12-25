#!/usr/bin/env bash
set -euo pipefail

# Minimal rootless OCI / Docker image puller & runner (host network only).
# Pulls directly from a Registry v2 API (no Docker daemon or root required),
# extracts layers with whiteout handling, and runs inside unshared namespaces
# (user, mount, UTS, IPC, PID) sharing the host network namespace.
#
# Dependencies: bash, curl, tar, gzip, sha256sum, unshare, python3
#
# Note: uses `unshare --user --map-root-user` (single UID map — no /etc/subuid,
# newuidmap, or sudo needed). The host kernel must allow unprivileged user
# namespaces.
#
# Usage:
#   ./run_image.sh [options] <image|path> [command [args...]]
#
# <image|path> can be:
#   - A remote image ref: alpine, alpine:3.20, ghcr.io/org/app:tag, img@sha256:...
#   - A local rootfs directory (left intact on exit)
#   - A local OCI image layout directory (contains index.json + blobs/)
#   - A local image tarball (docker save, oci-archive, or plain rootfs export)
#
# Options:
#   --cache DIR   Blob cache directory (default: ${XDG_CACHE_HOME:-$HOME/.cache}/oyuha-images)
#   --pull-only   Download and extract the rootfs, print its path, and exit
#   --keep        Do not delete the extracted rootfs after the container exits
#   -h, --help    Show this help message

usage() {
    sed -n '4,29p' "$0" | sed 's/^# \{0,1\}//'
}

die() {
    echo "error: $*" >&2
    exit 1
}

log() {
    echo "[oyuha] $*" >&2
}

require_cmd() {
    command -v "$1" >/dev/null 2>&1 || die "missing required command: $1"
}

map_arch() {
    case "$(uname -m)" in
        x86_64|amd64)   echo "amd64" ;;
        aarch64|arm64)  echo "arm64" ;;
        i386|i486|i586|i686) echo "386" ;;
        armv7l|armv7)   echo "arm/v7" ;;
        armv6l|armv6)   echo "arm/v6" ;;
        riscv64)        echo "riscv64" ;;
        s390x)          echo "s390x" ;;
        ppc64le)        echo "ppc64le" ;;
        *)              die "unsupported host architecture: $(uname -m)" ;;
    esac
}

# Parse an image reference into globals: REGISTRY, REPO, REF
parse_image_ref() {
    local raw="$1"
    local rest="$raw"
    local first_part

    REGISTRY="registry-1.docker.io"
    REF="latest"

    # Extract digest (@sha256:...) before touching ':'
    if [[ "$rest" == *"@"* ]]; then
        REF="${rest#*@}"
        rest="${rest%%@*}"
    elif [[ "${rest##*/}" == *":"* ]]; then
        REF="${rest##*:}"
        rest="${rest%:*}"
    fi

    # Detect explicit registry host (contains '.', ':', or equals 'localhost')
    if [[ "$rest" == *"/"* ]]; then
        first_part="${rest%%/*}"
        if [[ "$first_part" == *"."* || "$first_part" == *":"* || "$first_part" == "localhost" ]]; then
            REGISTRY="$first_part"
            REPO="${rest#*/}"
        else
            REPO="$rest"
        fi
    else
        REPO="$rest"
    fi

    # Normalize Docker Hub aliases and implicit library/ namespace
    case "$REGISTRY" in
        docker.io|index.docker.io|registry-1.docker.io)
            REGISTRY="registry-1.docker.io"
            if [[ "$REPO" != *"/"* ]]; then
                REPO="library/$REPO"
            fi
            ;;
    esac

    [[ -n "$REPO" ]] || die "invalid image reference: $raw"
    [[ -n "$REF" ]]  || die "invalid image tag/digest in: $raw"
}

# Fetch a URL with optional Bearer token into body file, saving response headers.
# Prints HTTP status code on stdout.
http_get() {
    local url="$1"
    local hdr_out="$2"
    local body_out="$3"
    local accept="${4:-}"
    local token="${5:-}"
    local -a args=(-sS -L -D "$hdr_out" -o "$body_out" -w "%{http_code}")

    [[ -n "$accept" ]] && args+=(-H "Accept: $accept")
    [[ -n "$token" ]]  && args+=(-H "Authorization: Bearer $token")

    curl "${args[@]}" "$url"
}

# Exchange a WWW-Authenticate: Bearer challenge for a registry token.
fetch_bearer_token() {
    local hdr_file="$1"
    local token_url
    local resp

    token_url="$(python3 - "$hdr_file" <<'PY'
import re, sys, urllib.parse

headers = open(sys.argv[1], "r", encoding="utf-8", errors="ignore").read().splitlines()
chal = None
for line in headers:
    if line.lower().startswith("www-authenticate:"):
        val = line.split(":", 1)[1].strip()
        if val.lower().startswith("bearer "):
            chal = val[7:]
            break

if not chal:
    sys.exit(1)

params = dict(re.findall(r'([A-Za-z_]+)="([^"]*)"', chal))
realm = params.pop("realm", None)
if not realm:
    sys.exit(1)

query = urllib.parse.urlencode(params)
print(f"{realm}?{query}" if query else realm)
PY
)" || return 1

    resp="$(curl -fsSL "$token_url")" || die "failed to fetch auth token from $token_url"
    AUTH_TOKEN="$(python3 -c '
import json, sys
data = json.load(sys.stdin)
tok = data.get("token") or data.get("access_token") or ""
print(tok)
' <<< "$resp")"
    [[ -n "$AUTH_TOKEN" ]] || die "auth server returned empty token"
}

# Download a blob by digest into CACHE_DIR/blobs/<algo>_<hex> with sha256 verification.
fetch_blob() {
    local digest="$1"
    local out_path="$CACHE_DIR/blobs/${digest//:/_}"
    local tmp_path="${out_path}.tmp.$$"
    local url="https://${REGISTRY}/v2/${REPO}/blobs/${digest}"
    local hdr_tmp="$WORK_DIR/blob.hdr"
    local status actual

    if [[ -f "$out_path" ]]; then
        echo "$out_path"
        return 0
    fi

    status="$(curl -sS -L -D "$hdr_tmp" -o "$tmp_path" -w "%{http_code}" \
        ${AUTH_TOKEN:+-H "Authorization: Bearer $AUTH_TOKEN"} "$url")"
    if [[ "$status" == "401" ]]; then
        fetch_bearer_token "$hdr_tmp" || die "unauthorized fetching blob $digest"
        status="$(curl -sS -L -o "$tmp_path" -w "%{http_code}" \
            -H "Authorization: Bearer $AUTH_TOKEN" "$url")"
    fi
    if [[ "$status" != "200" ]]; then
        rm -f "$tmp_path"
        die "failed to fetch blob $digest (HTTP $status)"
    fi

    if [[ "$digest" == sha256:* ]]; then
        local expected="${digest#sha256:}"
        actual="$(sha256sum "$tmp_path" | awk '{print $1}')"
        if [[ "$actual" != "$expected" ]]; then
            rm -f "$tmp_path"
            die "sha256 mismatch for $digest (got $actual)"
        fi
    fi

    mv -f "$tmp_path" "$out_path"
    echo "$out_path"
}

# Apply OCI/Docker whiteouts and extract a single layer tarball into $rootfs.
extract_layer() {
    local blob="$1"
    local media_type="$2"
    local rootfs="$3"
    local -a tar_decomp=()
    local -a tar_opts=(-C "$rootfs")

    case "$media_type" in
        *+gzip*|*.gzip)
            tar_decomp=(-z)
            ;;
        *+zstd*|*.zstd)
            require_cmd zstd
            tar_decomp=(--zstd)
            ;;
        *+tar|*.tar)
            tar_decomp=()
            ;;
        *)
            # Fallback: inspect magic bytes (gzip = 1f 8b, zstd = 28 b5 2f fd)
            local magic
            magic="$(od -An -tx1 -N4 "$blob" | tr -d ' \n')"
            if [[ "$magic" == 1f8b* ]]; then
                tar_decomp=(-z)
            elif [[ "$magic" == 28b52ffd ]]; then
                require_cmd zstd
                tar_decomp=(--zstd)
            fi
            ;;
    esac

    local rootless=0
    local exclude_file="$WORK_DIR/tar.exclude"
    : > "$exclude_file"

    if [[ "$(id -u)" -ne 0 ]]; then
        rootless=1
        tar_opts+=(--no-same-owner --delay-directory-restore)
        # Ensure directories created by lower layers remain writable by us
        find "$rootfs" -type d ! -perm -u=rwx -exec chmod u+rwx -- {} + 2>/dev/null || true
    fi

    # Pre-process whiteout files (.wh..wh..opq and .wh.<name>) and record any
    # block/char device nodes to skip when extracting rootless (no mknod).
    local entry clean dir base target
    while IFS= read -r entry; do
        [[ "$entry" == *".wh."* ]] || continue
        clean="${entry#./}"
        # Refuse path traversal
        case "/$clean/" in
            */../*) die "refusing unsafe path in layer: $entry" ;;
        esac
        base="${clean##*/}"
        if [[ "$clean" == */* ]]; then
            dir="${clean%/*}"
        else
            dir=""
        fi

        if [[ "$base" == ".wh..wh..opq" ]]; then
            target="${rootfs}${dir:+/$dir}"
            if [[ -d "$target" ]]; then
                chmod -R u+w -- "$target" 2>/dev/null || true
                find "$target" -mindepth 1 -maxdepth 1 -exec rm -rf -- {} +
            fi
        elif [[ "$base" == .wh.* && "$base" != .wh..wh.* ]]; then
            target="${rootfs}${dir:+/$dir}/${base#.wh.}"
            chmod -R u+w -- "$target" 2>/dev/null || true
            rm -rf -- "$target"
        fi
    done < <(tar "${tar_decomp[@]}" -tf "$blob")

    if [[ "$rootless" -eq 1 ]]; then
        # Skip char/block device nodes (mknod requires host root); we bind-mount
        # minimal host /dev nodes at runtime instead.
        tar "${tar_decomp[@]}" -tvf "$blob" | awk '
            /^[cb]/ {
                path = $0
                for (i = 0; i < 5; i++) sub(/^[^ ]+ +/, "", path)
                sub(/ link to .*$/, "", path)
                print path
            }
        ' >> "$exclude_file"
    fi

    tar "${tar_decomp[@]}" -xf "$blob" "${tar_opts[@]}" \
        --exclude='*/.wh.*' --exclude='.wh.*' \
        --exclude-from="$exclude_file"
}

# Load an OCI layout directory (index.json + blobs/) into $ROOTFS and set CONFIG_BLOB.
load_oci_layout() {
    local layout_dir="$1"
    local manifest_rel cfg_rel l_rel l_type
    local -a local_layers=()

    manifest_rel="$(python3 - "$layout_dir/index.json" "$HOST_ARCH" <<'PY'
import json, sys

idx = json.load(open(sys.argv[1], "r", encoding="utf-8"))
host_arch = sys.argv[2]
if "/" in host_arch:
    want_arch, want_var = host_arch.split("/", 1)
else:
    want_arch, want_var = host_arch, None

manifests = idx.get("manifests") or []
if not manifests:
    sys.exit(1)

chosen = None
for m in manifests:
    plat = m.get("platform") or {}
    if plat.get("os") == "linux" and plat.get("architecture") == want_arch:
        if want_var and plat.get("variant") != want_var:
            continue
        chosen = m
        break
if chosen is None:
    chosen = manifests[0]

digest = chosen["digest"]
algo, hexd = digest.split(":", 1)
print(f"blobs/{algo}/{hexd}")
PY
)" || die "failed to parse OCI index.json in $layout_dir"

    local manifest_path="$layout_dir/$manifest_rel"
    [[ -f "$manifest_path" ]] || die "OCI manifest missing: $manifest_path"

    # If the referenced blob is itself a multi-arch index, resolve one level deeper.
    local nested_rel
    nested_rel="$(python3 - "$manifest_path" "$HOST_ARCH" <<'PY'
import json, sys

doc = json.load(open(sys.argv[1], "r", encoding="utf-8"))
manifests = doc.get("manifests")
if not manifests:
    sys.exit(0)
host_arch = sys.argv[2]
if "/" in host_arch:
    want_arch, want_var = host_arch.split("/", 1)
else:
    want_arch, want_var = host_arch, None
for m in manifests:
    plat = m.get("platform") or {}
    if plat.get("os") == "linux" and plat.get("architecture") == want_arch:
        if want_var and plat.get("variant") != want_var:
            continue
        algo, hexd = m["digest"].split(":", 1)
        print(f"blobs/{algo}/{hexd}")
        sys.exit(0)
sys.exit(2)
PY
)" || die "no linux/${HOST_ARCH} manifest found in $manifest_path"

    if [[ -n "$nested_rel" ]]; then
        manifest_path="$layout_dir/$nested_rel"
        [[ -f "$manifest_path" ]] || die "OCI platform manifest missing: $manifest_path"
    fi

    cfg_rel="$(python3 - "$manifest_path" <<'PY'
import json, sys
digest = (json.load(open(sys.argv[1], "r", encoding="utf-8")).get("config") or {}).get("digest", "")
if ":" not in digest:
    sys.exit(1)
algo, hexd = digest.split(":", 1)
print(f"blobs/{algo}/{hexd}")
PY
)" || die "OCI manifest missing config.digest"

    CONFIG_BLOB="$layout_dir/$cfg_rel"
    [[ -f "$CONFIG_BLOB" ]] || die "OCI config blob missing: $CONFIG_BLOB"

    mapfile -t local_layers < <(python3 - "$manifest_path" <<'PY'
import json, sys
doc = json.load(open(sys.argv[1], "r", encoding="utf-8"))
for layer in doc.get("layers") or []:
    algo, hexd = layer["digest"].split(":", 1)
    print(f"blobs/{algo}/{hexd}\t{layer.get('mediaType', '')}")
PY
)
    [[ "${#local_layers[@]}" -gt 0 ]] || die "OCI manifest contains no layers"

    log "Extracting ${#local_layers[@]} layer(s) from OCI layout..."
    for entry in "${local_layers[@]}"; do
        IFS=$'\t' read -r l_rel l_type <<< "$entry"
        [[ -f "$layout_dir/$l_rel" ]] || die "OCI layer blob missing: $layout_dir/$l_rel"
        log "  extract ${l_rel##*/}..."
        extract_layer "$layout_dir/$l_rel" "$l_type" "$ROOTFS"
    done
}

# Load a local tarball (docker save, oci-archive, or flat rootfs export).
load_local_tar() {
    local tar_path="$1"
    local archive_dir="$WORK_DIR/archive"
    local -a tar_decomp=()
    local magic

    magic="$(od -An -tx1 -N4 "$tar_path" | tr -d ' \n')"
    if [[ "$magic" == 1f8b* ]]; then
        tar_decomp=(-z)
    elif [[ "$magic" == 28b52ffd ]]; then
        require_cmd zstd
        tar_decomp=(--zstd)
    fi

    # Peek at top-level metadata to distinguish image archives from flat rootfs tarballs
    local kind
    kind="$(tar "${tar_decomp[@]}" -tf "$tar_path" | awk '
        $0 == "manifest.json" || $0 == "./manifest.json" { m = 1 }
        $0 == "index.json"    || $0 == "./index.json"    { i = 1 }
        END {
            if (m)      print "docker"
            else if (i) print "oci"
            else        print "rootfs"
        }
    ')"

    if [[ "$kind" == "rootfs" ]]; then
        log "Extracting flat rootfs tarball: $tar_path"
        extract_layer "$tar_path" "" "$ROOTFS"
        return 0
    fi

    mkdir -p "$archive_dir"
    log "Unpacking local image archive ($kind): $tar_path"
    if [[ "$(id -u)" -ne 0 ]]; then
        tar "${tar_decomp[@]}" -xf "$tar_path" -C "$archive_dir" --no-same-owner --delay-directory-restore
    else
        tar "${tar_decomp[@]}" -xf "$tar_path" -C "$archive_dir"
    fi

    if [[ "$kind" == "docker" ]]; then
        local cfg_rel l_rel
        local -a local_layers=()
        cfg_rel="$(python3 - "$archive_dir/manifest.json" <<'PY'
import json, sys
entries = json.load(open(sys.argv[1], "r", encoding="utf-8"))
if not entries:
    sys.exit(1)
print(entries[0].get("Config", ""))
PY
)" || die "failed to parse manifest.json in $tar_path"

        if [[ -n "$cfg_rel" && -f "$archive_dir/$cfg_rel" ]]; then
            CONFIG_BLOB="$archive_dir/$cfg_rel"
        fi

        mapfile -t local_layers < <(python3 - "$archive_dir/manifest.json" <<'PY'
import json, sys
entries = json.load(open(sys.argv[1], "r", encoding="utf-8"))
for layer in entries[0].get("Layers") or []:
    print(layer)
PY
)
        [[ "${#local_layers[@]}" -gt 0 ]] || die "manifest.json contains no layers"

        log "Extracting ${#local_layers[@]} layer(s) from docker archive..."
        for l_rel in "${local_layers[@]}"; do
            [[ -f "$archive_dir/$l_rel" ]] || die "layer missing in archive: $l_rel"
            log "  extract ${l_rel}..."
            extract_layer "$archive_dir/$l_rel" "" "$ROOTFS"
        done
    else
        load_oci_layout "$archive_dir"
    fi
}

# --- Argument parsing ---
CACHE_DIR="${XDG_CACHE_HOME:-$HOME/.cache}/oyuha-images"
PULL_ONLY=0
KEEP_ROOTFS=0
IMAGE=""
declare -a USER_CMD=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        --cache)
            [[ $# -ge 2 ]] || die "--cache requires a directory"
            CACHE_DIR="$2"
            shift 2
            ;;
        --pull-only)
            PULL_ONLY=1
            shift
            ;;
        --keep)
            KEEP_ROOTFS=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        --)
            shift
            break
            ;;
        -*)
            die "unknown option: $1"
            ;;
        *)
            break
            ;;
    esac
done

[[ $# -ge 1 ]] || { usage >&2; exit 1; }
IMAGE="$1"
shift
USER_CMD=("$@")

# --- Check dependencies ---
for cmd in tar gzip python3; do
    require_cmd "$cmd"
done
if [[ "$PULL_ONLY" -eq 0 ]]; then
    require_cmd unshare
fi

HOST_ARCH="$(map_arch)"
WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/oyuha.XXXXXX")"
ROOTFS=""
CONFIG_BLOB=""
LOCAL_ROOTFS_DIR=0
HOSTNAME_VAL=""

cleanup() {
    chmod -R u+w -- "$WORK_DIR" 2>/dev/null || true
    rm -rf -- "$WORK_DIR"
    if [[ "$LOCAL_ROOTFS_DIR" -eq 0 && "$PULL_ONLY" -eq 0 && "$KEEP_ROOTFS" -eq 0 && -n "$ROOTFS" && -d "$ROOTFS" ]]; then
        chmod -R u+w -- "$ROOTFS" 2>/dev/null || true
        rm -rf -- "$ROOTFS" 2>/dev/null || true
    fi
}
trap cleanup EXIT

if [[ -d "$IMAGE" && -f "$IMAGE/index.json" && -d "$IMAGE/blobs" ]]; then
    # Local OCI image layout directory
    ROOTFS="$(mktemp -d "${TMPDIR:-/tmp}/oyuha-rootfs.XXXXXX")"
    HOSTNAME_VAL="$(basename "$(cd "$IMAGE" && pwd)")"
    load_oci_layout "$IMAGE"
elif [[ -d "$IMAGE" ]]; then
    # Local pre-extracted rootfs directory (never deleted on exit)
    [[ "$PULL_ONLY" -eq 0 ]] || { echo "$IMAGE"; exit 0; }
    ROOTFS="$(cd "$IMAGE" && pwd)"
    LOCAL_ROOTFS_DIR=1
    KEEP_ROOTFS=1
    HOSTNAME_VAL="$(basename "$ROOTFS")"
    log "Using local rootfs directory: $ROOTFS"
elif [[ -f "$IMAGE" ]]; then
    # Local tarball (docker save, oci-archive, or flat rootfs export)
    ROOTFS="$(mktemp -d "${TMPDIR:-/tmp}/oyuha-rootfs.XXXXXX")"
    HOSTNAME_VAL="$(basename "$IMAGE")"
    HOSTNAME_VAL="${HOSTNAME_VAL%.tar.gz}"
    HOSTNAME_VAL="${HOSTNAME_VAL%.tar.zst}"
    HOSTNAME_VAL="${HOSTNAME_VAL%.tgz}"
    HOSTNAME_VAL="${HOSTNAME_VAL%.tar}"
    load_local_tar "$IMAGE"
else
    # Remote Registry v2 image
    for cmd in curl sha256sum; do
        require_cmd "$cmd"
    done

    parse_image_ref "$IMAGE"
    AUTH_TOKEN=""
    HOSTNAME_VAL="${REPO##*/}"

    mkdir -p "$CACHE_DIR/blobs"
    ROOTFS="$(mktemp -d "${TMPDIR:-/tmp}/oyuha-rootfs.XXXXXX")"

    ACCEPT_MANIFEST="application/vnd.oci.image.index.v1+json,application/vnd.docker.distribution.manifest.list.v2+json,application/vnd.oci.image.manifest.v1+json,application/vnd.docker.distribution.manifest.v2+json"

    MANIFEST_URL="https://${REGISTRY}/v2/${REPO}/manifests/${REF}"
    HDR_FILE="$WORK_DIR/manifest.hdr"
    MANIFEST_FILE="$WORK_DIR/manifest.json"

    log "Resolving ${REGISTRY}/${REPO}:${REF} (${HOST_ARCH})..."
    STATUS="$(http_get "$MANIFEST_URL" "$HDR_FILE" "$MANIFEST_FILE" "$ACCEPT_MANIFEST" "$AUTH_TOKEN")"
    if [[ "$STATUS" == "401" ]]; then
        fetch_bearer_token "$HDR_FILE" || die "registry requires unsupported authentication"
        STATUS="$(http_get "$MANIFEST_URL" "$HDR_FILE" "$MANIFEST_FILE" "$ACCEPT_MANIFEST" "$AUTH_TOKEN")"
    fi
    [[ "$STATUS" == "200" ]] || die "failed to fetch manifest (HTTP $STATUS): $(head -c 300 "$MANIFEST_FILE")"

    # Resolve multi-arch index / manifest list if returned
    PLATFORM_DIGEST="$(python3 - "$MANIFEST_FILE" "$HOST_ARCH" <<'PY'
import json, sys

doc = json.load(open(sys.argv[1], "r", encoding="utf-8"))
host_arch = sys.argv[2]
if "/" in host_arch:
    want_arch, want_var = host_arch.split("/", 1)
else:
    want_arch, want_var = host_arch, None

manifests = doc.get("manifests")
if not manifests:
    sys.exit(0)

# Prefer exact linux + arch + variant match
for m in manifests:
    plat = m.get("platform") or {}
    if plat.get("os") != "linux" or plat.get("architecture") != want_arch:
        continue
    if want_var and plat.get("variant") != want_var:
        continue
    print(m["digest"])
    sys.exit(0)

sys.exit(2)
PY
)" || {
        rc=$?
        if [[ "$rc" -eq 2 ]]; then
            die "no linux/${HOST_ARCH} manifest found for ${IMAGE}"
        fi
        die "failed to parse manifest JSON"
    }

    if [[ -n "$PLATFORM_DIGEST" ]]; then
        MANIFEST_URL="https://${REGISTRY}/v2/${REPO}/manifests/${PLATFORM_DIGEST}"
        STATUS="$(http_get "$MANIFEST_URL" "$HDR_FILE" "$MANIFEST_FILE" "$ACCEPT_MANIFEST" "$AUTH_TOKEN")"
        [[ "$STATUS" == "200" ]] || die "failed to fetch platform manifest $PLATFORM_DIGEST (HTTP $STATUS)"
    fi

    # Extract config digest and layer list
    CONFIG_DIGEST="$(python3 - "$MANIFEST_FILE" <<'PY'
import json, sys
doc = json.load(open(sys.argv[1], "r", encoding="utf-8"))
cfg = doc.get("config") or {}
print(cfg.get("digest", ""))
PY
)"
    [[ -n "$CONFIG_DIGEST" ]] || die "manifest is missing config.digest"

    CONFIG_BLOB="$(fetch_blob "$CONFIG_DIGEST")"

    mapfile -t LAYERS < <(python3 - "$MANIFEST_FILE" <<'PY'
import json, sys
doc = json.load(open(sys.argv[1], "r", encoding="utf-8"))
for layer in doc.get("layers") or []:
    print(f"{layer['digest']}\t{layer.get('mediaType', '')}")
PY
)
    [[ "${#LAYERS[@]}" -gt 0 ]] || die "manifest contains no layers"

    log "Downloading and extracting ${#LAYERS[@]} layer(s)..."
    for entry in "${LAYERS[@]}"; do
        IFS=$'\t' read -r l_digest l_type <<< "$entry"
        l_blob="$(fetch_blob "$l_digest")"
        log "  extract ${l_digest:0:19}..."
        extract_layer "$l_blob" "$l_type" "$ROOTFS"
    done
fi

if [[ "$PULL_ONLY" -eq 1 ]]; then
    KEEP_ROOTFS=1
    echo "$ROOTFS"
    exit 0
fi

# Read Env, WorkingDir, Entrypoint, Cmd from image config JSON (if present)
CONFIG_PARSED="$WORK_DIR/config.env.json"
if [[ -n "$CONFIG_BLOB" && -f "$CONFIG_BLOB" ]]; then
    python3 - "$CONFIG_BLOB" "$CONFIG_PARSED" <<'PY'
import json, sys
cfg = json.load(open(sys.argv[1], "r", encoding="utf-8")).get("config") or {}
out = {
    "env": cfg.get("Env") or [],
    "cwd": cfg.get("WorkingDir") or "/",
    "cmd": (cfg.get("Entrypoint") or []) + (cfg.get("Cmd") or []),
}
json.dump(out, open(sys.argv[2], "w", encoding="utf-8"))
PY
else
    echo '{"env":[],"cwd":"/","cmd":[]}' > "$CONFIG_PARSED"
fi

# Choose command: explicit CLI args override image Entrypoint/Cmd
declare -a RUN_CMD=()
if [[ "${#USER_CMD[@]}" -gt 0 ]]; then
    RUN_CMD=("${USER_CMD[@]}")
else
    mapfile -t RUN_CMD < <(python3 -c '
import json, sys
for item in json.load(open(sys.argv[1]))["cmd"]:
    print(item)
' "$CONFIG_PARSED")
    if [[ "${#RUN_CMD[@]}" -eq 0 ]]; then
        RUN_CMD=("/bin/sh")
    fi
fi

# Copy host DNS config for host-network resolution (don't overwrite user's local rootfs)
mkdir -p "$ROOTFS/etc" "$ROOTFS/proc" "$ROOTFS/sys" "$ROOTFS/dev" "$ROOTFS/tmp"
if [[ -r /etc/resolv.conf && ( "$LOCAL_ROOTFS_DIR" -eq 0 || ! -e "$ROOTFS/etc/resolv.conf" ) ]]; then
    rm -f "$ROOTFS/etc/resolv.conf"
    cp /etc/resolv.conf "$ROOTFS/etc/resolv.conf"
fi
if [[ -r /etc/hosts && ( "$LOCAL_ROOTFS_DIR" -eq 0 || ! -e "$ROOTFS/etc/hosts" ) ]]; then
    rm -f "$ROOTFS/etc/hosts"
    cp /etc/hosts "$ROOTFS/etc/hosts"
fi

# Build unshare flags (host network is intentionally inherited: NO --net flag).
# Always run rootless via --user --map-root-user when invoked as non-root.
declare -a UNSHARE_FLAGS=(--mount --uts --ipc --pid --fork)
if [[ "$(id -u)" -ne 0 ]]; then
    UNSHARE_FLAGS+=(--user --map-root-user)
    if ! unshare "${UNSHARE_FLAGS[@]}" true 2>/dev/null; then
        echo "error: rootless namespaces are blocked on this kernel/sandbox." >&2
        echo "Check:" >&2
        echo "  sysctl kernel.unprivileged_userns_clone" >&2
        echo "  sysctl kernel.apparmor_restrict_unprivileged_userns" >&2
        exit 1
    fi
fi

HOSTNAME_VAL="${HOSTNAME_VAL//[^a-zA-Z0-9._-]/-}"

log "Running in host network namespace (rootless=$([[ "$(id -u)" -ne 0 ]] && echo yes || echo no)): ${RUN_CMD[*]}"

# Kept in a variable so `python3 -c "$EXEC_PY"` leaves fd 0 (stdin/TTY) untouched
# for interactive shells (a heredoc would replace stdin with EOF).
read -r -d '' EXEC_PY <<'PY' || true
import json, os, stat, sys

rootfs = sys.argv[1]
cfg = json.load(open(sys.argv[2], "r", encoding="utf-8"))
cmd = sys.argv[3:]

env = {}
for item in cfg.get("env") or []:
    if "=" in item:
        k, v = item.split("=", 1)
        env[k] = v
env.setdefault("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin")
env.setdefault("HOME", "/root")
env.setdefault("TERM", os.environ.get("TERM", "xterm"))

cwd = cfg.get("cwd") or "/"

os.chroot(rootfs)
try:
    os.chdir(cwd)
except OSError:
    os.chdir("/")

# Resolve cmd[0] manually after chroot and call os.execve directly:
# os.execvp lazily imports `warnings`, which fails once chrooted
# into a container rootfs without the host Python stdlib.
prog = cmd[0]
if "/" in prog:
    exec_path = prog
else:
    exec_path = None
    for d in env["PATH"].split(":"):
        cand = os.path.join(d or ".", prog)
        try:
            st = os.stat(cand)
        except OSError:
            continue
        if stat.S_ISREG(st.st_mode) and os.access(cand, os.X_OK):
            exec_path = cand
            break
    if exec_path is None:
        sys.stderr.write(f"error: command not found in container PATH: {prog}\n")
        sys.exit(127)

try:
    os.execve(exec_path, cmd, env)
except FileNotFoundError:
    sys.stderr.write(f"error: command not found: {exec_path}\n")
    sys.exit(127)
except PermissionError as e:
    sys.stderr.write(f"error: cannot execute {exec_path}: {e.strerror}\n")
    sys.exit(126)
PY

EXEC_PY="$EXEC_PY" unshare "${UNSHARE_FLAGS[@]}" /bin/bash -euo pipefail -c '
    rootfs="$1"
    cfg_json="$2"
    hostname_val="$3"
    shift 3

    mount --make-rprivate / 2>/dev/null || true
    hostname "$hostname_val" 2>/dev/null || true

    mount -t proc proc "$rootfs/proc"

    # Bind /sys recursively (works in rootless userns with shared host network)
    if ! (mount --rbind /sys "$rootfs/sys" && mount --make-rslave "$rootfs/sys"); then
        mount --bind /sys "$rootfs/sys"
    fi

    # Bind individual device nodes instead of --rbind /dev (avoids locked
    # submount failures in unprivileged user namespaces).
    mkdir -p "$rootfs/dev/pts" "$rootfs/dev/shm"
    for dev in null zero full random urandom tty; do
        if [[ -e "/dev/$dev" ]]; then
            if [[ ! -e "$rootfs/dev/$dev" || -L "$rootfs/dev/$dev" ]]; then
                rm -f "$rootfs/dev/$dev"
                : > "$rootfs/dev/$dev"
            fi
            mount --bind "/dev/$dev" "$rootfs/dev/$dev"
        fi
    done
    ln -snf /proc/self/fd "$rootfs/dev/fd"
    ln -snf /proc/self/fd/0 "$rootfs/dev/stdin"
    ln -snf /proc/self/fd/1 "$rootfs/dev/stdout"
    ln -snf /proc/self/fd/2 "$rootfs/dev/stderr"
    mount -t tmpfs -o mode=1777 tmpfs "$rootfs/dev/shm" 2>/dev/null || true
    if mount -t devpts -o newinstance,ptmxmode=0666 devpts "$rootfs/dev/pts" 2>/dev/null; then
        ln -snf pts/ptmx "$rootfs/dev/ptmx"
    fi

    exec python3 -c "$EXEC_PY" "$rootfs" "$cfg_json" "$@"
' _ "$ROOTFS" "$CONFIG_PARSED" "$HOSTNAME_VAL" "${RUN_CMD[@]}"
