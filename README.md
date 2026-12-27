# oyuha

A minimal, rootless Linux container runner and image puller written entirely in freestanding C (zero libc, zero bash, zero Python).

## Features

- **Zero libc / zero dynamic linking** — single static binary (`runner/oyuha`) targeting Linux `x86_64`, `i386`, and `arm64`.
- **Rootless container runtime** — single-UID user namespace (`CLONE_NEWUSER`), mount/cgroup/UTS/IPC/PID isolation, `/proc`, read-only `/sys`, minimal `/dev` bind mounts, `pivot_root` (with `chroot` fallback), `PR_SET_NO_NEW_PRIVS`, `chdir`, and direct `execve`.
- **Network modes** — `--net=host` (default, shares host network) and `--net=none` (isolated network namespace with loopback brought up).
- **Pure C image puller (`runner/pull.c`)** — calls `curl` or `wget` (whichever is in `PATH`) via `exec_cmd()` only on a cache miss (or `--pull`), parses JSON with `libjson.a`, verifies SHA-256 with `libsha.a`, and decompresses/extracts `.tar.gz` layers with `libtar.a`.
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
  vdso.h       # ELF64/ELF32 vDSO symbol resolver
runner/        # Standalone oyuha binary (main.c + pull.{c,h})
example/       # Minimal zero-libc hello + vDSO clock_gettime example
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
./oyuha --net=none ubuntu:noble bash   # isolated netns (loopback only)
./oyuha --pull ubuntu:noble bash       # force re-pull from registry
./oyuha ./my_rootfs /bin/sh            # run a local rootfs directory
```

Rootless execution requires unprivileged user namespaces on the host kernel (`kernel.unprivileged_userns_clone` / `kernel.apparmor_restrict_unprivileged_userns`).

## License

[MIT](LICENSE)
