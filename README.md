# oyuha

A minimal, rootless Linux container runner built in freestanding C (zero libc) with a thin bash image puller.

## Features

- **Zero libc / zero dynamic linking** — static freestanding binaries targeting Linux `x86_64`, `i386`, and `arm64`.
- **Rootless container runner (`runner/oyuha-run`)** — single-UID user namespace (`CLONE_NEWUSER`), mount/UTS/IPC/PID isolation, `/proc`, `/sys`, minimal `/dev` bind mounts, `chroot`, `chdir`, and direct `execve`.
- **Network modes** — `--net=host` (default, shares host network) and `--net=none` (isolated network namespace with loopback brought up).
- **Thin bash puller (`oyuha`)** — pulls and caches OCI/Docker images once via `curl`/`tar`/`gzip`/`sha256sum`; repeat runs execute straight through `oyuha-run` offline.
- **Modular freestanding libraries:**
  - `lib/libstd.a` — raw syscalls (`amd64`/`i386`/`arm64`), vDSO parser & resolver (`DT_GNU_HASH`/`DT_HASH`), `_start` entry + `argv`/`envp`, file I/O (`open`, `create`, `read`, `write`, `seek`, `tell`, `close`), `mmap`-backed `malloc`/`calloc`/`realloc`/`free`.
  - `lib/json/libjson.a` — RFC 8259 JSON parser and lookup helpers.
  - `lib/sha/libsha.a` — streaming FIPS 180-4 SHA-256.
  - `lib/tar/libtar.a` — RFC 1951/1952 DEFLATE/`gzip` decoder + POSIX ustar/GNU/PAX `tar` parser & extractor (with path-traversal checks and `.wh.<name>` whiteouts).

## Layout

```text
lib/
  syscall/     # Per-arch syscall backends (amd64, arm64, x86)
  json/        # libjson.a
  sha/         # libsha.a
  tar/         # libtar.a (gzip + tar)
  std.{c,h}    # Core runtime, _start, file I/O, formatting helpers
  alloc.c      # mmap/munmap allocator
  vdso.h       # ELF64/ELF32 vDSO symbol resolver
runner/        # oyuha-run container runtime (links libstd.a + libjson.a)
example/       # Minimal zero-libc hello + vDSO clock_gettime example
oyuha          # Bash wrapper: check cache -> pull on miss -> exec oyuha-run
run_image.sh   # Standalone prototype bash script (registry + local archives)
```

## Build

Each component has its own `Makefile`:

```bash
make -C lib
make -C lib/json
make -C lib/sha
make -C lib/tar
make -C runner
make -C example run
```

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
