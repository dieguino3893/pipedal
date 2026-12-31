---
---
# Building PiPedal on the desktop (x86_64 test build and arm64 cross build)

PiPedal can be compiled on the desktop so source changes do not require compiling on the Raspberry Pi.

## Quick build

```bash
./build-local.sh x86      # native binary for local checks: build-x86/src/pipedal (Linux x86_64)
./build-local.sh arm64    # cross-compiled binary for the Pi: build-arm64/src/pipedal (Linux arm64)
```

The frontend is built separately with `cd vite && npm run build` (or `./build.sh` inside `vite/`).

## Local dependencies on this machine

The build was set up without root by extracting Debian packages into `$HOME/.local`:

- `$HOME/.local/pipedal-deps`: `liblilv-dev`, `libboost1.83-dev`, `libzip-dev` and runtime symlinks for the native x86_64 build.
- `$HOME/.local/aarch64-cross`: Debian `g++-14-aarch64-linux-gnu` cross compiler plus arm64 sysroot runtime libraries and headers.

`build-local.sh` picks these locations automatically (`PIPEDAL_DEPS` and `PIPEDAL_CROSS` override them).

On a machine with normal sudo access, the native prerequisites are the packages listed in [BuildPrerequisites.md](BuildPrerequisites.md):

```bash
sudo apt install cmake ninja-build build-essential g++ git \
  liblilv-dev libboost-dev libsystemd-dev libasound2-dev uuid-dev \
  authbind libavahi-client-dev libnm-dev libicu-dev libzip-dev \
  libpipewire-0.3-dev libbz2-dev libssl-dev
```

A clean build needs the git submodules populated (`git submodule update --init --recursive`).

## Architecture note

- The `x86` binary is for local compilation/testing only; it cannot be copied to the Raspberry Pi.
- The `arm64` binary is a Linux aarch64 executable suitable for deployment to the Pi (copy to `/usr/sbin/pipedald` with a backup and service restart).
