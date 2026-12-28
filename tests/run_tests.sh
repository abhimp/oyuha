#!/usr/bin/env bash
set -euo pipefail

# Freestanding unit tests for oyuha libraries and runner helpers.
# Runs with zero libc against release/include and release/lib.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
INC_DIR="${INC_DIR:-${ROOT_DIR}/release/include}"
LIB_DIR="${LIB_DIR:-${ROOT_DIR}/release/lib}"
OUT_DIR="${OUT_DIR:-${ROOT_DIR}}"
CC="${CC:-gcc}"

CFLAGS=(-Wall -Wextra -Werror -O2 -ffreestanding -fno-builtin -fno-stack-protector
        -fno-asynchronous-unwind-tables -fno-pie -I"${ROOT_DIR}" -I"${INC_DIR}")
LDFLAGS=(-nostdlib -nostartfiles -static -Wl,-e,_start -Wl,--build-id=none)
LIBS=(-L"${LIB_DIR}" -ltar -lsha -ljson -lstd)

T="$(mktemp -d "${TMPDIR:-/tmp}/oyuha-tests.XXXXXX")"
trap 'rm -rf -- "$T"' EXIT

# --- Build tar/gzip/whiteout/symlink-escape fixtures ---
mkdir -p "$T/l1/dir" "$T/l1/rm_dir/sub" "$T/l1/opq"
echo "keep" > "$T/l1/dir/keep.txt"
echo "rm1"  > "$T/l1/rm_dir/a.txt"
echo "rm2"  > "$T/l1/rm_dir/sub/b.txt"
echo "old"  > "$T/l1/opq/old.txt"
ln -s keep.txt "$T/l1/dir/sym.txt"
ln "$T/l1/dir/keep.txt" "$T/l1/dir/hard.txt"
tar -czf "$T/layer1.tar.gz" -C "$T/l1" .

mkdir -p "$T/l2/opq"
touch "$T/l2/.wh.rm_dir"
touch "$T/l2/opq/.wh..wh..opq"
echo "new" > "$T/l2/opq/new.txt"
tar -czf "$T/layer2.tar.gz" -C "$T/l2" .

printf "FIRST-" | gzip -c > "$T/multi.gz"
printf "SECOND-XYZ" | gzip -c >> "$T/multi.gz"

python3 - "$T/stored.gz" "$T/trav.tar" "$T/sym_esc.tar" <<'PY'
import io, sys, tarfile, zlib

# Stored DEFLATE (level=0) gzip member
data = b"STORED-" * 200
co = zlib.compressobj(level=0, method=zlib.DEFLATED, wbits=31)
open(sys.argv[1], "wb").write(co.compress(data) + co.flush())

# Path-traversal tar (../escape.txt)
with tarfile.open(sys.argv[2], "w") as tf:
    payload = b"pwn"
    ti = tarfile.TarInfo("../escape.txt")
    ti.size = len(payload)
    tf.addfile(ti, io.BytesIO(payload))

# Symlink-escape tar (esc -> /tmp, then esc/pwn.txt)
with tarfile.open(sys.argv[3], "w") as tf:
    ti = tarfile.TarInfo("esc")
    ti.type = tarfile.SYMTYPE
    ti.linkname = "/tmp"
    tf.addfile(ti)
    payload = b"pwn"
    ti2 = tarfile.TarInfo("esc/pwn.txt")
    ti2.size = len(payload)
    tf.addfile(ti2, io.BytesIO(payload))
PY

KEEP_SHA="$(sha256sum "$T/l1/dir/keep.txt" | awk '{print $1}')"

# HTTP header fixtures for pull.c
printf 'HTTP/2 401\r\nwww-authenticate: Bearer realm="https://auth.docker.io/token",service="registry.docker.io",scope="repository:library/ubuntu:pull"\r\n\r\n' > "$T/h401.txt"
printf 'HTTP/2 401\r\nwww-authenticate: Bearer realm="x"\r\n\r\nHTTP/1.1 307 Temporary Redirect\r\n\r\nHTTP/2 200\r\n\r\n' > "$T/hredir.txt"
printf '  HTTP/1.1 401 Unauthorized\n  WWW-Authenticate: Bearer realm="https://auth.docker.io/token"\n' > "$T/hwget.txt"

cat > "$T/test_all.c" <<EOF
#include "std.h"
#include "net.h"
#include "syscall/syscall.h"
#include "json/json.h"
#include "sha/sha256.h"
#include "tar/gzip.h"
#include "tar/tar.h"
#include "runner/pull.h"

static int streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}

static unsigned char *slurp(const char *path, unsigned long *out_len)
{
    long fd = open(path, O_RDONLY, 0);
    long sz;
    unsigned char *buf;
    unsigned long got = 0;
    if (fd < 0) return (unsigned char *)0;
    sz = seek(fd, 0, SEEK_END);
    if (sz < 0) { close(fd); return (unsigned char *)0; }
    seek(fd, 0, SEEK_SET);
    buf = (unsigned char *)malloc((unsigned long)sz + 1);
    if (!buf) { close(fd); return (unsigned char *)0; }
    while (got < (unsigned long)sz) {
        long n = read(fd, buf + got, (unsigned long)sz - got);
        if (n <= 0) { free(buf); close(fd); return (unsigned char *)0; }
        got += (unsigned long)n;
    }
    buf[got] = '\0';
    close(fd);
    *out_len = got;
    return buf;
}

static int test_alloc(void)
{
    unsigned char *a, *b, *big, *z, *r;
    unsigned long i;
    if (malloc(0) != (void *)0) return 1;
    free((void *)0);
    a = (unsigned char *)malloc(17);
    b = (unsigned char *)malloc(64);
    if (!a || !b || ((unsigned long)a & 15UL) || ((unsigned long)b & 15UL)) return 2;
    free(a);
    free(b);
    big = (unsigned char *)malloc(128UL * 1024UL);
    if (!big) return 3;
    big[0] = 0x5A;
    free(big);
    if (calloc(~0UL, 2) != (void *)0) return 4;
    z = (unsigned char *)calloc(64, 8);
    if (!z) return 5;
    for (i = 0; i < 64 * 8; i++) if (z[i] != 0) return 6;
    z[0] = 77;
    r = (unsigned char *)realloc(z, 90000);
    if (!r || r[0] != 77) return 7;
    if (realloc(r, 16) != r) return 8;
    if (realloc(r, 0) != (void *)0) return 9;
    return 0;
}

static int test_net(void)
{
    short flags = 0;
    if (sizeof(struct sockaddr) != 16) return 10;
    if (sizeof(unsigned long) == 8 && sizeof(struct ifreq) != 40) return 11;
    if (sizeof(unsigned long) == 4 && sizeof(struct ifreq) != 32) return 12;
    if (__builtin_offsetof(struct ifreq, ifr_ifru.ifru_flags) != 16) return 13;
    if (net_if_get_flags("lo", &flags) != 0) return 14;
    if (!(flags & IFF_UP)) return 15;
    return 0;
}

static int test_json(void)
{
    const char *s = "{\"n\":42,\"neg\":-7,\"s\":\"a\\\\nb\\\\uD83D\\\\uDE00\",\"arr\":[true,null]}";
    struct json_value *doc = json_parse(s, cstr_len(s));
    long n = 0;
    if (!doc) return 20;
    if (json_to_long(json_get(doc, "n"), &n) != 0 || n != 42) return 21;
    if (json_to_long(json_get(doc, "neg"), &n) != 0 || n != -7) return 22;
    if (!streq(json_get_str(doc, "s"), "a\nb\xF0\x9F\x98\x80")) return 23;
    if (json_at(json_get(doc, "arr"), 0)->v.b != 1) return 24;
    json_free(doc);
    if (json_parse("[1,]", 4) != (void *)0) return 25;
    if (json_parse("{\"a\":1,}", 8) != (void *)0) return 26;
    if (json_parse("\"\\\\uD800\"", 8) != (void *)0) return 27;
    return 0;
}

static int test_sha256(void)
{
    unsigned char d[SHA256_DIGEST_SIZE];
    char hex[SHA256_HEX_SIZE];
    struct sha256_ctx ctx;
    const char *msg = "abc";
    unsigned long i;

    sha256_sum("", 0, d);
    sha256_hex(d, hex);
    if (!streq(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855")) return 30;

    sha256_init(&ctx);
    for (i = 0; i < 3; i++) sha256_update(&ctx, msg + i, 1);
    sha256_final(&ctx, d);
    sha256_hex(d, hex);
    if (!streq(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")) return 31;
    return 0;
}

static int test_tar_gzip(void)
{
    unsigned char *buf, *out;
    unsigned long blen, olen;
    unsigned char d[SHA256_DIGEST_SIZE];
    char hex[SHA256_HEX_SIZE];

    /* Multi-member gzip */
    buf = slurp("$T/multi.gz", &blen);
    if (!buf || gzip_decompress(buf, blen, &out, &olen) != GZIP_OK) return 40;
    free(buf);
    if (olen != cstr_len("FIRST-SECOND-XYZ")) return 41;
    free(out);

    /* Stored block gzip */
    buf = slurp("$T/stored.gz", &blen);
    if (!buf || gzip_decompress(buf, blen, &out, &olen) != GZIP_OK) return 42;
    free(buf);
    if (olen != 7UL * 200UL) return 43;
    free(out);

    /* Corrupt CRC */
    buf = slurp("$T/multi.gz", &blen);
    buf[blen - 1] ^= 0xFF;
    if (gzip_decompress(buf, blen, &out, &olen) != GZIP_ERR_CRC) return 44;
    free(buf);

    /* Extract layer1 + layer2 (.wh.rm_dir non-empty + .wh..wh..opq) */
    buf = slurp("$T/layer1.tar.gz", &blen);
    if (!buf || tar_extract_auto(buf, blen, "$T/out") != TAR_OK) return 45;
    free(buf);
    buf = slurp("$T/layer2.tar.gz", &blen);
    if (!buf || tar_extract_auto(buf, blen, "$T/out") != TAR_OK) return 46;
    free(buf);

    /* Verify non-empty dir whiteout removed rm_dir */
    if (sys_faccessat(AT_FDCWD, "$T/out/rm_dir", F_OK, 0) == 0) return 47;
    /* Verify opaque dir whiteout cleared old.txt and kept new.txt */
    if (sys_faccessat(AT_FDCWD, "$T/out/opq/old.txt", F_OK, 0) == 0) return 48;
    if (sys_faccessat(AT_FDCWD, "$T/out/opq/new.txt", F_OK, 0) != 0) return 49;

    /* Verify keep.txt SHA-256 + symlink + hardlink */
    out = slurp("$T/out/dir/keep.txt", &olen);
    if (!out) return 50;
    sha256_sum(out, olen, d);
    sha256_hex(d, hex);
    free(out);
    if (!streq(hex, "$KEEP_SHA")) return 51;
    if (sys_faccessat(AT_FDCWD, "$T/out/dir/sym.txt", F_OK, 0) != 0) return 52;
    if (sys_faccessat(AT_FDCWD, "$T/out/dir/hard.txt", F_OK, 0) != 0) return 53;

    /* Path traversal MUST be rejected */
    buf = slurp("$T/trav.tar", &blen);
    if (!buf || tar_extract_auto(buf, blen, "$T/evil1") != TAR_ERR_PATH) return 54;
    free(buf);

    /* Symlink escape MUST be rejected */
    buf = slurp("$T/sym_esc.tar", &blen);
    if (!buf || tar_extract_auto(buf, blen, "$T/evil2") != TAR_ERR_PATH) return 55;
    free(buf);
    return 0;
}

static int test_std_exec(void)
{
    char *p = find_in_path("sh");
    char *argv[4] = { (char *)"sh", (char *)"-c", (char *)"echo err >&2; exit 5", (char *)0 };
    unsigned char *ebuf;
    unsigned long elen;
    if (!p) return 60;
    free(p);
    if (system("true") != 0) return 61;
    if (system("exit 7") != 7) return 62;
    if (exec_cmd(argv, "$T/err.txt") != 5) return 63;
    ebuf = slurp("$T/err.txt", &elen);
    if (!ebuf || !streq((const char *)ebuf, "err\n")) return 64;
    free(ebuf);
    return 0;
}

int main(void)
{
    int rc;
    if ((rc = test_alloc()) != 0) return rc;
    if ((rc = test_net()) != 0) return rc;
    if ((rc = test_json()) != 0) return rc;
    if ((rc = test_sha256()) != 0) return rc;
    if ((rc = test_tar_gzip()) != 0) return rc;
    if ((rc = test_std_exec()) != 0) return rc;
    print_str("ALL OYUHA UNIT TESTS PASSED\n");
    return 0;
}
EOF

"${CC}" "${CFLAGS[@]}" "${LDFLAGS[@]}" -o "$T/test_all" "$T/test_all.c" "${LIBS[@]}"
"$T/test_all"

# Separate white-box test for pull.c + http.c + unpack.c
cat > "$T/test_pull.c" <<EOF
#include "runner/http.h"
#include "runner/unpack.h"
#include "runner/pull.c"

int main(void)
{
    struct oyuha_image_ref ref;
    char *auth = (char *)0;
    const char *layers[2] = { "$T/layer1.tar.gz", "$T/layer2.tar.gz" };

    /* Docker Hub shorthand normalization */
    if (image_ref_parse("ubuntu:noble", &ref) != 0) return 1;
    if (!streq(ref.scheme, "https") ||
        !streq(ref.registry, "registry-1.docker.io") ||
        !streq(ref.repo, "library/ubuntu") ||
        !streq(ref.ref, "noble")) return 2;
    image_ref_free(&ref);

    /* Non-Docker registry */
    if (image_ref_parse("ghcr.io/org/app:v1", &ref) != 0) return 3;
    if (!streq(ref.scheme, "https") ||
        !streq(ref.registry, "ghcr.io") ||
        !streq(ref.repo, "org/app") ||
        !streq(ref.ref, "v1")) return 4;
    image_ref_free(&ref);

    /* Local registry defaults to http:// */
    if (image_ref_parse("localhost:5000/my/app:dev", &ref) != 0) return 10;
    if (!streq(ref.scheme, "http") ||
        !streq(ref.registry, "localhost:5000") ||
        !streq(ref.repo, "my/app") ||
        !streq(ref.ref, "dev") ||
        !streq(ref.hostname, "app")) return 11;
    image_ref_free(&ref);

    /* Explicit http:// and https:// scheme override */
    if (image_ref_parse("http://reg.internal:5000/team/svc:1", &ref) != 0) return 12;
    if (!streq(ref.scheme, "http") ||
        !streq(ref.registry, "reg.internal:5000") ||
        !streq(ref.repo, "team/svc") ||
        !streq(ref.ref, "1")) return 13;
    image_ref_free(&ref);

    if (image_ref_parse("https://localhost:5000/team/svc:1", &ref) != 0) return 14;
    if (!streq(ref.scheme, "https") ||
        !streq(ref.registry, "localhost:5000") ||
        !streq(ref.repo, "team/svc") ||
        !streq(ref.ref, "1")) return 15;
    image_ref_free(&ref);

    /* HTTP header parsing (HTTP/2, redirect reset, wget -S) */
    if (http_parse_headers("$T/h401.txt", &auth) != 401 || !auth) return 5;
    free(auth); auth = (char *)0;
    if (http_parse_headers("$T/hredir.txt", &auth) != 200 || auth != (char *)0) return 6;
    if (http_parse_headers("$T/hwget.txt", &auth) != 401 || !auth) return 7;
    free(auth);

    /* Streaming SHA-256 verification */
    if (verify_sha256_file("$T/l1/dir/keep.txt", "sha256:$KEEP_SHA") != 0) return 8;
    if (verify_sha256_file("$T/l1/dir/keep.txt", "sha256:0000000000000000000000000000000000000000000000000000000000000000") == 0) return 9;

    /* Decoupled unpack_image_layers (also usable with NULL config for plain tarballs) */
    if (unpack_image_layers((const char *)0, layers, 2, "$T/unpacked_img") != 0) return 16;
    if (sys_faccessat(AT_FDCWD, "$T/unpacked_img/.ready", F_OK, 0) != 0) return 17;
    if (sys_faccessat(AT_FDCWD, "$T/unpacked_img/rootfs/rm_dir", F_OK, 0) == 0) return 18;
    if (sys_faccessat(AT_FDCWD, "$T/unpacked_img/rootfs/opq/new.txt", F_OK, 0) != 0) return 19;

    print_str("ALL PULLER TESTS PASSED\n");
    return 0;
}
EOF

"${CC}" "${CFLAGS[@]}" "${LDFLAGS[@]}" -o "$T/test_pull" "$T/test_pull.c" "${ROOT_DIR}/runner/http.c" "${ROOT_DIR}/runner/unpack.c" "${LIBS[@]}"
"$T/test_pull"

# Test pasta_resolve precedence (PATH -> <cache_dir>/bin/pasta -> download) & pinned arch metadata
cat > "$T/test_pasta.c" <<EOF
#include "runner/pasta.h"
#include "std.h"

static int streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}

int main(void)
{
    char *p;
    if (cstr_len(pasta_asset_sha256()) != 64) return 1;
#if defined(__x86_64__)
    if (!streq(pasta_asset_name(), "pasta-linux-amd64")) return 2;
#elif defined(__aarch64__)
    if (!streq(pasta_asset_name(), "pasta-linux-arm64")) return 2;
#elif defined(__i386__)
    if (!streq(pasta_asset_name(), "pasta-linux-386")) return 2;
#endif
    /* Cache hit when <cache_dir>/bin/pasta is executable */
    p = pasta_resolve("$T/pcache");
    if (!p || !streq(p, "$T/pcache/bin/pasta")) return 3;
    free(p);
    print_str("ALL PASTA RESOLVE TESTS PASSED\n");
    return 0;
}
EOF
mkdir -p "$T/pcache/bin"
printf '#!/bin/sh\nexit 0\n' > "$T/pcache/bin/pasta"
chmod +x "$T/pcache/bin/pasta"
"${CC}" "${CFLAGS[@]}" "${LDFLAGS[@]}" -o "$T/test_pasta" "$T/test_pasta.c" "${ROOT_DIR}/runner/pasta.c" "${ROOT_DIR}/runner/http.c" "${LIBS[@]}"
"$T/test_pasta"

# Verify PATH takes precedence over cached <cache_dir>/bin/pasta
mkdir -p "$T/fakebin"
printf '#!/bin/sh\nexit 0\n' > "$T/fakebin/pasta"
chmod +x "$T/fakebin/pasta"
cat > "$T/test_pasta_path.c" <<EOF
#include "runner/pasta.h"
#include "std.h"
static int streq(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}
int main(void)
{
    char *p = pasta_resolve("$T/pcache");
    if (!p || !streq(p, "$T/fakebin/pasta")) return 4;
    free(p);
    return 0;
}
EOF
"${CC}" "${CFLAGS[@]}" "${LDFLAGS[@]}" -o "$T/test_pasta_path" "$T/test_pasta_path.c" "${ROOT_DIR}/runner/pasta.c" "${ROOT_DIR}/runner/http.c" "${LIBS[@]}"
PATH="$T/fakebin:$PATH" "$T/test_pasta_path"

# CLI tests for `oyuha images` and `oyuha ps`
if [[ -x "${OUT_DIR}/oyuha" ]]; then
    mkdir -p "$T/cache/images/reg_app_v1" "$T/cache/images/partial_img" "$T/cache/containers"
    printf 'ghcr.io/org/app:v1\n' > "$T/cache/images/reg_app_v1/ref"
    : > "$T/cache/images/reg_app_v1/.ready"

    IMG_OUT="$("${OUT_DIR}/oyuha" images --cache "$T/cache")"
    echo "$IMG_OUT" | grep -q 'ghcr.io/org/app:v1'
    echo "$IMG_OUT" | grep -q 'ready'
    echo "$IMG_OUT" | grep -q 'partial_img'
    echo "$IMG_OUT" | grep -q 'partial'

    # Register a running container (current shell PID) and a dead container (stale PID -> reconciled to stopped, upper/ preserved)
    mkdir -p "$T/cache/containers/live0001/upper" "$T/cache/containers/dead0001/upper" "$T/cache/containers/stop0001/upper"
    printf 'keep\n' > "$T/cache/containers/dead0001/upper/persist.txt"
    printf 'id=live0001\npid=%s\nstatus=running\nimage=ubuntu:noble\nrootfs=/tmp/r1\nnet=none\nhostname=test\narg=/bin/sh\narg=-l\n' "$$" > "$T/cache/containers/live0001/state"
    printf 'id=dead0001\npid=999999\nstatus=running\nimage=dead:1\nrootfs=/tmp/r2\nnet=host\nhostname=dead\narg=/bin/false\n' > "$T/cache/containers/dead0001/state"
    printf 'id=stop0001\npid=0\nstatus=stopped\nexit_code=7\nimage=alpine:3\nrootfs=/tmp/r3\nnet=host\nhostname=alp\narg=/bin/sh\n' > "$T/cache/containers/stop0001/state"

    # Default `ps` shows only running
    PS_OUT="$("${OUT_DIR}/oyuha" ps --cache "$T/cache")"
    echo "$PS_OUT" | grep -q 'live0001'
    echo "$PS_OUT" | grep -q 'ubuntu:noble'
    echo "$PS_OUT" | grep -q 'running'
    if echo "$PS_OUT" | grep -qE 'dead0001|stop0001'; then
        echo "stopped/stale container should not appear in default oyuha ps" >&2
        exit 1
    fi
    # Dead container's upper/ data MUST be preserved and state reconciled to stopped
    if [[ ! -f "$T/cache/containers/dead0001/upper/persist.txt" ]]; then
        echo "dead container upper/ data was deleted" >&2
        exit 1
    fi
    grep -q 'status=stopped' "$T/cache/containers/dead0001/state"

    # `ps -a` shows all containers including stopped and exited(7)
    PSA_OUT="$("${OUT_DIR}/oyuha" ps -a --cache "$T/cache")"
    echo "$PSA_OUT" | grep -q 'live0001'
    echo "$PSA_OUT" | grep -q 'dead0001'
    echo "$PSA_OUT" | grep -q 'stop0001'
    echo "$PSA_OUT" | grep -q 'exited(7)'

    # `ps -q` shows only running ID; `ps -aq` shows all IDs without header
    PSQ_OUT="$("${OUT_DIR}/oyuha" ps -q --cache "$T/cache")"
    [[ "$PSQ_OUT" == "live0001" ]]
    PSAQ_OUT="$("${OUT_DIR}/oyuha" ps -aq --cache "$T/cache")"
    echo "$PSAQ_OUT" | grep -q 'live0001'
    echo "$PSAQ_OUT" | grep -q 'dead0001'
    echo "$PSAQ_OUT" | grep -q 'stop0001'
    if echo "$PSAQ_OUT" | grep -q 'CONTAINER'; then
        echo "ps -aq should not print header" >&2
        exit 1
    fi

    # `stop` on already-stopped container is idempotent; missing IDs fail cleanly
    "${OUT_DIR}/oyuha" stop --cache "$T/cache" stop0001
    if "${OUT_DIR}/oyuha" stop --cache "$T/cache" no_such_id 2>/dev/null; then
        echo "expected failure stopping missing container" >&2; exit 1
    fi
    if "${OUT_DIR}/oyuha" start --cache "$T/cache" no_such_id 2>/dev/null; then
        echo "expected failure starting missing container" >&2; exit 1
    fi
    if "${OUT_DIR}/oyuha" start --cache "$T/cache" live0001 2>/dev/null; then
        echo "expected failure starting already-running container" >&2; exit 1
    fi
    if "${OUT_DIR}/oyuha" stop --cache "$T/cache" ../escape 2>/dev/null; then
        echo "expected failure for invalid container id" >&2; exit 1
    fi

    # `rm` refuses running container without -f, rejects traversal, deletes stopped container + upper/
    if "${OUT_DIR}/oyuha" rm --cache "$T/cache" live0001 2>/dev/null; then
        echo "expected rm to refuse running container without -f" >&2; exit 1
    fi
    if "${OUT_DIR}/oyuha" rm --cache "$T/cache" ../escape 2>/dev/null; then
        echo "expected rm to reject invalid container id" >&2; exit 1
    fi
    "${OUT_DIR}/oyuha" rm --cache "$T/cache" stop0001 dead0001
    if [[ -e "$T/cache/containers/stop0001" || -e "$T/cache/containers/dead0001" ]]; then
        echo "rm did not delete stopped container directories" >&2; exit 1
    fi

    # `create` initializes a stopped container and prints its ID; `run --rm` cleans up
    mkdir -p "$T/empty_rootfs"
    CREATED_ID="$("${OUT_DIR}/oyuha" create --cache "$T/cache" "$T/empty_rootfs" /bin/sh)"
    [[ -d "$T/cache/containers/${CREATED_ID}/upper" ]]
    grep -q 'status=stopped' "$T/cache/containers/${CREATED_ID}/state"
    "${OUT_DIR}/oyuha" ps -aq --cache "$T/cache" | grep -q "^${CREATED_ID}$"
    "${OUT_DIR}/oyuha" rm --cache "$T/cache" "$CREATED_ID"
    [[ ! -e "$T/cache/containers/${CREATED_ID}" ]]

    # `run --rm` removes container directory even after exit/failure
    "${OUT_DIR}/oyuha" run --rm --cache "$T/rmcache" "$T/empty_rootfs" /bin/true >/dev/null 2>&1 || true
    RM_LEFT="$("${OUT_DIR}/oyuha" ps -aq --cache "$T/rmcache")"
    [[ -z "$RM_LEFT" ]]
    echo "ALL CLI STATE TESTS PASSED"

    # CLI validation tests for -v / --volume
    mkdir -p "$T/empty_rootfs" "$T/vol_src"
    if "${OUT_DIR}/oyuha" -v "no_colon" "$T/empty_rootfs" /bin/true 2>/dev/null; then
        echo "expected failure for volume missing colon" >&2; exit 1
    fi
    if "${OUT_DIR}/oyuha" -v "$T/vol_src:relative/path" "$T/empty_rootfs" /bin/true 2>/dev/null; then
        echo "expected failure for relative volume container path" >&2; exit 1
    fi
    if "${OUT_DIR}/oyuha" -v "$T/vol_src:/a/../b" "$T/empty_rootfs" /bin/true 2>/dev/null; then
        echo "expected failure for '..' in volume container path" >&2; exit 1
    fi
    if "${OUT_DIR}/oyuha" -v "$T/vol_src:/" "$T/empty_rootfs" /bin/true 2>/dev/null; then
        echo "expected failure for volume mounted on '/'" >&2; exit 1
    fi
    if "${OUT_DIR}/oyuha" -v "$T/vol_src:/data:bad" "$T/empty_rootfs" /bin/true 2>/dev/null; then
        echo "expected failure for invalid volume mode" >&2; exit 1
    fi
    VOL_ERR="$("${OUT_DIR}/oyuha" --volume="$T/does_not_exist:/data:ro" "$T/empty_rootfs" /bin/true 2>&1 || true)"
    echo "$VOL_ERR" | grep -q "volume source not found"
    echo "ALL CLI VOLUME TESTS PASSED"

    # Local tarball extraction + SHA-256 cache-key test (using example/rootfs_amd64.tgz if present)
    if [[ -f "${ROOT_DIR}/example/rootfs_amd64.tgz" ]]; then
        TAR_SHA="$(sha256sum "${ROOT_DIR}/example/rootfs_amd64.tgz" | awk '{print $1}')"
        # unshare is blocked in restricted sandboxes, so allow non-zero exit from run_rootfs
        "${OUT_DIR}/oyuha" --cache "$T/tcache" "${ROOT_DIR}/example/rootfs_amd64.tgz" /bin/true >/dev/null 2>&1 || true
        if [[ ! -f "$T/tcache/images/tar_${TAR_SHA}/.ready" ]]; then
            echo "local tarball was not extracted under tar_<sha256> cache dir" >&2
            exit 1
        fi
        if [[ ! -x "$T/tcache/images/tar_${TAR_SHA}/rootfs/bin/busybox" ]]; then
            echo "busybox missing after extracting example/rootfs_amd64.tgz" >&2
            exit 1
        fi
        # Confirm `oyuha images` lists the extracted tarball as ready
        TIMG_OUT="$("${OUT_DIR}/oyuha" images --cache "$T/tcache")"
        echo "$TIMG_OUT" | grep -q 'rootfs_amd64.tgz'
        echo "$TIMG_OUT" | grep -q 'ready'
        # Confirm second run skips extraction when .ready exists for matching SHA-256
        rm -f "$T/tcache/images/tar_${TAR_SHA}/rootfs/etc/passwd"
        "${OUT_DIR}/oyuha" --cache "$T/tcache" "${ROOT_DIR}/example/rootfs_amd64.tgz" /bin/true >/dev/null 2>&1 || true
        if [[ -e "$T/tcache/images/tar_${TAR_SHA}/rootfs/etc/passwd" ]]; then
            echo "cached tarball was unexpectedly re-extracted" >&2
            exit 1
        fi
        # Confirm --pull forces re-extraction even when .ready exists
        "${OUT_DIR}/oyuha" --pull --cache "$T/tcache" "${ROOT_DIR}/example/rootfs_amd64.tgz" /bin/true >/dev/null 2>&1 || true
        if [[ ! -f "$T/tcache/images/tar_${TAR_SHA}/rootfs/etc/passwd" ]]; then
            echo "--pull did not re-extract cached tarball" >&2
            exit 1
        fi
        echo "ALL LOCAL TARBALL TESTS PASSED"
    fi
fi
