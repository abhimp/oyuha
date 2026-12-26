# oyuha

A minimal, rootless Linux container runner and image puller written entirely in freestanding C (zero libc, zero bash, zero Python).

## Features

- **Zero libc / zero dynamic linking** — single static binary (`runner/oyuha`) targeting Linux `x86_64`, `i386`, and `arm64`.
- **Rootless container runtime** — single-UID user namespace (`CLONE_NEWUSER`), mount/UTS/IPC/PID isolation, `/proc`, `/sys`, minimal `/dev` bind mounts, `chroot`, `chdir`, and direct `execve`.
- **Network modes** — `--net=host` (default, shares host network) and `--net=none` (isolated network namespace with loopback brought up).
- **Pure C image puller (`runner/pull.c`)** — calls `curl` or `wget` (whichever is in `PATH`) via `exec_cmd()` only on a cache miss (or `--pull`), parses JSON with `libjson.a`, verifies SHA-256 with `libsha.a`, and decompresses/extracts `.tar.gz` layers with `libtar.a`.
- **Modular freestanding libraries:**
  - `lib/libstd.a` — raw syscalls (`amd64`/`i386`/`arm64`), vDSO parser & resolver (`DT_GNU_HASH`/`DT_HASH`), `_start` entry + `argv`/`envp`, file I/O (`open`, `create`, `read`, `write`, `seek`, `tell`, `close`), `mmap`-backed `malloc`/`calloc`/`realloc`/`free`, `find_in_path`, `exec_cmd`, and `system`.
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
  std.{c,h}    # Core runtime, _start, file I/O, system/exec_cmd, helpers
  alloc.c      # mmap/munmap allocator
  vdso.h       # ELF64/ELF32 vDSO symbol resolver
runner/        # Standalone oyuha binary (main.c + pull.{c,h})
example/       # Minimal zero-libc hello + vDSO clock_gettime example
```

## Build

Run `make` from the repository root (outputs `.o` to `build/`, headers and `.a` archives to `release/`, and executables to `out/`):

```bash
make            # builds everything into build/, release/, and out/
make run        # runs out/hello
make clean      # removes build/, release/, and out/
```

Optional overrides: `CC`, `AR`, `CFLAGS`, `LDFLAGS`, `ROOT_DIR`, `BUILD_DIR`, `RELEASE_DIR`, `OUT_DIR`, `LIB_DIR`. Each subdirectory `Makefile` has standalone defaults and never invokes another `Makefile` (consumers expect dependencies in `LIB_DIR`).

## Usage

```bash
./out/oyuha ubuntu:noble bash              # host network (default), pulls once
./out/oyuha ubuntu:noble bash              # instant offline cache hit
./out/oyuha --net=none ubuntu:noble bash   # isolated netns (loopback only)
./out/oyuha --pull ubuntu:noble bash       # force re-pull from registry
./out/oyuha ./my_rootfs /bin/sh            # run a local rootfs directory
```

Rootless execution requires unprivileged user namespaces on the host kernel (`kernel.unprivileged_userns_clone` / `kernel.apparmor_restrict_unprivileged_userns`).

## License

[MIT](LICENSE)
