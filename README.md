# oyuha

A minimal, rootless Linux container runner and image puller written entirely in freestanding C (zero libc, zero bash, zero Python).

## Features

- **Zero libc / zero dynamic linking** — single static binary (`./oyuha`) targeting Linux `x86_64`, `i386`, and `arm64`.
- **Rootless container runtime** — single-UID user namespace (`CLONE_NEWUSER`), mount/cgroup/UTS/IPC/PID isolation, per-container writable `overlayfs` (`userxattr`, Linux >= 5.11) keeping image `rootfs/` immutable and persisting `upper/` across exits, `/proc`, read-only `/sys`, minimal `/dev` bind mounts, `-v`/`--volume` bind mounts (`host:container[:ro|rw]`), `pivot_root` (with `chroot` fallback), `PR_SET_NO_NEW_PRIVS`, `chdir`, and direct `execve`.
- **Network modes** — `--net=host` (default, shares host network), `--net=none` (isolated network namespace with loopback brought up), and `--net=pasta` (isolated rootless networking via `pasta`: checks `PATH`, then `<cache_dir>/bin/pasta`, then auto-downloads the pinned static `musl` binary from [`abhimp/pasta-static`](https://github.com/abhimp/pasta-static) and verifies its SHA-256).
- **Modular pure C image puller (`runner/{http,pull,unpack}.{c,h}`):**
  - `http.{c,h}` — `curl`/`wget` transport via `exec_cmd()` and HTTP/1.x + HTTP/2 header parsing.
  - `pull.{c,h}` — OCI Distribution v2 client (`https://` default, `http://` explicit or for `localhost`/`127.0.0.1`), isolated Docker Hub shorthand, unified 401 Bearer auth retry, JSON parsing (`libjson.a`), and streaming SHA-256 verification (`libsha.a`).
  - `unpack.{c,h}` — layer/tarball extraction via `libtar.a` (used for OCI layers and local `.tar`/`.tar.gz`/`.tgz` rootfs tarballs, cached once by SHA-256), host DNS copy, and `.ready` marker.
- **Modular freestanding libraries:**
  - `lib/libstd.a` — raw syscalls (`amd64`/`i386`/`arm64`), vDSO parser & resolver (`DT_GNU_HASH`/`DT_HASH`), `_start` entry + `argv`/`envp`, file I/O (`open`, `create`, `read`, `write`, `seek`, `tell`, `close`), `mmap`-backed `malloc`/`calloc`/`realloc`/`free`, `net` (`struct ifreq` / `net_if_up`), `find_in_path`, `exec_cmd`, and `system`.
  - `lib/json/libjson.a` — RFC 8259 JSON parser and lookup helpers.
  - `lib/sha/libsha.a` — streaming FIPS 180-4 SHA-256.
  - `lib/tar/libtar.a` — RFC 1951/1952 DEFLATE/`gzip` decoder + POSIX ustar/GNU/PAX `tar` parser & extractor (with path-traversal/symlink-escape checks and `.wh.<name>` / `.wh..wh..opq` whiteouts).

## Layout

```text
lib/
  syscall/     # Per-arch syscall backends (amd64, arm64, x86)
  json/        # libjson.a
  sha/         # libsha.a
  tar/         # libtar.a (gzip + tar)
  std.{c,h}    # Core runtime, _start, file I/O, system/exec_cmd, helpers
  alloc.c      # mmap/munmap allocator
  net.{c,h}    # Linux UAPI ifreq / net_if_* helpers
  vdso.h       # ELF64/ELF32 vDSO symbol resolver
runner/        # Standalone oyuha binary (main.c + http/pull/unpack/state/pasta.{c,h})
example/       # Minimal zero-libc hello + vDSO clock_gettime example
tests/         # Freestanding unit test suite (run_tests.sh)
```

## Build

Run `make` from the repository root (outputs `.o` to `build/`, headers and `.a` archives to `release/`, and executables to the root directory):

```bash
make            # builds everything (./oyuha, ./hello, build/, release/)
make debug      # builds with -g3 -O0 -DDEBUG (run `make clean debug` when switching)
make test       # runs freestanding unit tests (tests/run_tests.sh)
make run        # runs ./hello
make clean      # removes build artifacts, ./oyuha, and ./hello
```

Optional overrides: `CC`, `AR`, `CFLAGS`, `LDFLAGS`, `ROOT_DIR`, `BUILD_DIR`, `RELEASE_DIR`, `OUT_DIR`, `LIB_DIR`. Each subdirectory `Makefile` has standalone defaults and never invokes another `Makefile` (consumers expect dependencies in `LIB_DIR`).

## Usage

```bash
./oyuha ubuntu:noble bash              # host network (default), pulls once
./oyuha ubuntu:noble bash              # instant offline cache hit
./oyuha ghcr.io/org/app:v1 /bin/sh     # non-Docker OCI registry
./oyuha localhost:5000/app:dev /bin/sh # local registry (defaults to http://)
./oyuha images                         # list cached images
./oyuha create ubuntu:noble bash       # create container (stopped), prints <id>
./oyuha run --rm ubuntu:noble echo hi  # run and auto-remove container dir on exit
./oyuha ps                             # list running containers
./oyuha ps -a                          # list all containers (including stopped)
./oyuha ps -aq                         # list all container IDs only
./oyuha start <id> [cmd [args...]]     # restart a stopped container (keeps upper/)
./oyuha stop <id>                      # stop a running container (SIGTERM, then SIGKILL)
./oyuha rm [-f] <id> [id...]           # remove stopped container(s) and upper/ (-f stops first)
./oyuha --net=pasta ubuntu:noble bash  # isolated rootless netns via pasta (auto-cached)
./oyuha --net=none ubuntu:noble bash   # isolated netns (loopback only)
./oyuha --pull ubuntu:noble bash       # force re-pull from registry
./oyuha -v ./data:/data:ro ubuntu:noble ls /data  # bind-mount host dir read-only
./oyuha example/rootfs_amd64.tgz /bin/sh # local tarball (extracted once, keyed by SHA-256)
./oyuha ./my_rootfs /bin/sh            # run a local rootfs directory
```

Rootless execution requires Linux >= 5.11 (for rootless `overlayfs` with `userxattr`) and unprivileged user namespaces on the host kernel (`kernel.unprivileged_userns_clone` / `kernel.apparmor_restrict_unprivileged_userns`). Each container's writable layer persists under `<cache_dir>/containers/<id>/upper/`.

## License

[MIT](LICENSE)
