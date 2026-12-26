# Contributing to tessera

Thank you for considering a contribution to **tessera**, an experimental Wayland tiling compositor written from scratch in **Odin** with an **OpenGL ES 3** renderer and a minimal C shim over `libwayland-server`.

Before opening a pull request, please read [`DESIGN.md`](./DESIGN.md) (the canonical design document, written in Japanese) and skim [`README.md`](./README.md). By contributing, you agree that your contributions are licensed under the project's **MIT License**.

---

## 1. Project principles (please keep these intact)

- **No `wlroots`, no Smithay, no XWayland.** Protocol semantics, role management, buffer lifetime tracking, compositing, and window management are implemented in this repository.
- **C shim for protocol plumbing, Odin for policy.** Keep `wl_*` resource lifecycle, protocol validation, and protocol error reporting in `c_shim/`. Keep tiling, focus policy, animation, camera/FX decisions, and test orchestration in `src/` (Odin).
- **Surface roles are immutable.** Once a `wl_surface` has a role (xdg_toplevel=1, popup=2, subsurface=3, layer-shell=4, IME popup=5, cursor=6, session lock=7, DND icon=8), assigning a different role must post a fatal protocol error (typically `wl_surface` role error or the requesting interface's `ROLE` error). Never silently reassign roles.
- **Never stall client frame callbacks.** When a commit is rejected or gated (e.g. waiting for `ack_configure` or lock-surface first ack), still flush `wl_surface.frame` callbacks so clients never block forever on their next frame.
- **Always handle `wl_resource` teardown.** Register destroy listeners on client objects referenced by server state (surfaces, sources, offers, buffers) and clear back-pointers before freeing structs. Avoid double-free and use-after-free when clients disconnect abruptly or die from a protocol error.
- **Session lock is a security boundary.** Once session lock is latched, normal windows, popups, layer-shell surfaces, IME popups, DND icons, and compositor cursors must never be drawn, and keyboard/pointer input must never reach normal clients until an explicit `unlock_and_destroy`. If the lock client dies after `locked` was sent, the session stays locked.
- **Be honest about verification status.** `tessera` runs nested on existing Wayland compositors and under WSLg. TTY/KMS backend code exists and passes non-hardware checks, but **real-hardware TTY/KMS behavior is not yet verified**. Do not claim hardware verification unless you ran it on real hardware.

## 2. Repository layout

| Path | Purpose |
| --- | --- |
| `src/` | Odin compositor entry point (`main.odin`), WM/layout (`wm/`), animation (`anim/`), config (`config/`), scene/policy helpers (`scene/`), renderer (`render/`), protocol FFI (`shim/`) |
| `c_shim/` | C protocol shims over `libwayland-server` (`server_shim.c` core, plus `data_shim.c`, `xdg_shim.c`, `layer_shim.c`, `ime_shim.c`, `subsurface_shim.c`, `dmabuf_shim.c`, `cursor_shim.c`, `activation_shim.c`, `session_lock_shim.c`, etc.) |
| `protocols/` | Vendored Wayland protocol XML files (`*.xml`) |
| `tests/` | C Wayland test clients spawned by the in-process milestone self-tests |
| `assets/`, `scripts/` | Session wrapper (`tessera-session`) and `install.sh` |
| `build.sh` | Scanner code generation, C shim + protocol compilation, test client build, and Odin binary build |
| `THIRD_PARTY_NOTICES` | License notices for vendored XML/protocol code — keep up to date |

## 3. Building

Install dependencies (see `README.md` for full package lists; a minimum set for nested development):

```bash
# Debian / Ubuntu (including WSLg)
sudo apt install build-essential clang pkgconf wayland-protocols libwayland-dev \
  libdrm-dev libgbm-dev libegl1-mesa-dev libgles2-mesa-dev libxkbcommon-dev \
  libseat-dev libinput-dev libudev-dev foot waybar libwlroots-dev
# Also install an Odin compiler (https://odin-lang.org/) in PATH.

./build.sh
# Output binary: ./build/tessera
```

Run nested inside an existing Wayland session (including WSLg with `XDG_RUNTIME_DIR=/mnt/wslg/runtime-dir` and `WAYLAND_DISPLAY=wayland-0`):

```bash
./build/tessera --spawn-foot
# Or with a custom socket name so parallel instances never collide:
./build/tessera --socket my-tessera --spawn-foot
```

## 4. Testing (required before submitting)

### 4.1 Unit tests

Pure logic lives in Odin subpackages and is tested with `core:testing` in `*_test.odin` files. Run all four suites:

```bash
for pkg in wm config anim scene; do
    odin test src/$pkg -out:/tmp/tessera-test-$pkg
done
```

Each run must exit with code `0` and report `All tests were successful.`

### 4.2 Milestone self-tests

Milestone self-tests run inside the compositor process via `--m*-test` flags, spawn helper binaries from `./build/` (built automatically by `build.sh` from `tests/*.c`), verify protocol logs and screenshot pixels, and print `[self-test] PASS` before exiting with code `0`.

```bash
./build/tessera --socket ts-self   --self-test --spawn-foot
./build/tessera --socket ts-m3     --m3-test --config /tmp/tessera-m3-test.toml
./build/tessera --socket ts-m3b    --m3b-test
./build/tessera --socket ts-m3b-fc --m3b-test --fcitx   # needs fcitx5 + mozc root (TESSERA_FCITX5_ROOT)
./build/tessera --socket ts-m5     --m5-test
./build/tessera --socket ts-m6     --m6-test
./build/tessera --socket ts-m7     --m7-test
./build/tessera --socket ts-m8     --m8-test
./build/tessera --socket ts-m9     --m9-test
./build/tessera --socket ts-m10    --m10-test
```

Practical notes:

- Use a **unique `--socket`** per run and make sure previous `tessera` / `foot` / `m*_client` processes from your runs are not still holding sockets or logs.
- Helper clients write logs to `/tmp/tessera-m<X>-<tag>.log`; self-tests save screenshots as `/tmp/*.ppm` (P6). **Inspect new or changed screenshots visually** (convert PPM to PNG) in addition to checking automated pixel assertions.
- Do not weaken pixel tolerances or delete checks just to make a test pass. If behavior intentionally changes, update the test expectations and explain why in the PR.

### 4.3 Packaging and shell script checks

If you touch `scripts/install.sh` or `assets/tessera-session`:

```bash
bash -n scripts/install.sh
bash -n assets/tessera-session
STAGE=$(mktemp -d)
DESTDIR="$STAGE" PREFIX=/usr ./scripts/install.sh
grep "^Exec=" "$STAGE/share/wayland-sessions/tessera.desktop"
rm -rf "$STAGE"
```

Confirm script files are committed with executable mode (`100755`):

```bash
git ls-files -s scripts/install.sh assets/tessera-session
# If mode is 100644: git update-index --chmod=+x scripts/install.sh assets/tessera-session
```

## 5. Coding style and file hygiene

- **Line endings and encoding:** UTF-8 **without BOM**, **LF** (`\n`) line endings for source files, shell scripts, XML, and Markdown. Never commit CRLF on `*.sh` or `tessera-session` (it breaks `/usr/bin/env bash` on Linux).
- **Odin:** follow existing style in `src/` (4-space indentation, `snake_case` names, `snake_case :: proc(...)`). Put pure policy functions in `wm/`, `config/`, `anim/`, or `scene/` so they can be unit tested without EGL/Wayland.
- **C:** follow `c_shim/` conventions (4-space indentation, `ts_` prefix for exported functions, `static` for file-local helpers, `struct ts_server` and `struct ts_surface_ctx` in `shim_internal.h`).
- **Internal vs public headers:**
  - `c_shim/server_shim.h` is the public boundary with Odin. Any C function called from Odin must be declared here and in `src/shim/server.odin` (inside the `foreign` block with `proc "c" ... ---` or the matching convention used by neighboring declarations).
  - `c_shim/shim_internal.h` is for C-shim-to-C-shim declarations and internal structs.
- **Log prefixes:** `[tessera]` for compositor messages, `[dnd]` / `[session-lock]` for subsystem diagnostics, `[mX-test]` for self-test progress, and `[self-test] PASS` only on full success.
- **Git commits:** use concise imperative English subjects (e.g. `M8: ext_session_lock_v1, wl_data_device drag-and-drop, and CONTRIBUTING.md`). Keep unrelated refactors out of feature commits. Never commit `build/` outputs, `.ppm` screenshots, or credentials.

## 6. How to add a new Wayland protocol

Use `protocols/ext-session-lock-v1.xml` + `c_shim/session_lock_shim.c` (or `activation_shim.c` for a simpler v1 example) as a template:

1. **Vendor the XML** into `protocols/`. Check whether the interface name has a `z` prefix in upstream staging (some do not, e.g. `xdg_activation_v1`, while `ext_session_lock_manager_v1` also has none). Verify exact error enum constant names in generated `*-server-protocol.h`.
2. **Update `THIRD_PARTY_NOTICES`** with the upstream copyright notice and license (usually MIT).
3. **Wire `build.sh`:** run `wayland-scanner server-header`, `client-header`, and `code` into `GEN_DIR`, compile the protocol C file into an object in `$BUILD_DIR`, compile the new `c_shim/<name>_shim.c` (or add it to an existing C compile unit list), and link the server object into `tessera`. Link client protocol `.o` files into any `tests/*.c` binary that needs them.
4. **Implement the shim:**
   - Create the global in an `int ts_<name>_init(ts_server *s)` function (`wl_global_create`), register it in `server_shim.c`'s `ts_server_create` init chain, and clean up in `ts_server_destroy`.
   - Assign roles on creation requests and reject conflicting roles via `wl_resource_post_error`.
   - Integrate `surface_handle_commit` and `surface_on_destroy` in `server_shim.c` so role-specific commit checks run before normal toplevel handling and teardown never leaks or double-destroys state.
   - Verify clients with `wl_resource_get_client(a) == wl_resource_get_client(b)` when pairing resources (surfaces, outputs, offers, sources) from a request.
5. **Expose compositor hooks:** declare public C functions in `server_shim.h` and `src/shim/server.odin`; wire Odin callbacks or state flags in `src/main.odin`.
6. **Render and route input correctly:** handle any new surface role in `on_surface_committed` without inserting it into the tiling tree (`wm.tree_insert`), exclude non-toplevel roles from `ptr_hit_test` / focus heuristics, and add pure policy logic plus unit tests under `src/`.
7. **Write an integration self-test:** add `tests/mX_client.c` with explicit modes (happy path, protocol error modes, focus/input verification) and a `--mX-test` orchestrator in `src/main.odin` modeled after `m8_self_test_cb`. Test both valid behavior and protocol-error rejection.
8. **Document it:** bump `DESIGN.md` to a new version with a new `## N.` chapter describing the invariants, design tradeoffs, verification steps, and remaining limitations, and update `README.md` (Status block, English milestone section, Japanese self-test section, roadmap table).

## 7. Pull request checklist

- [ ] `./build.sh` succeeds without new C or Odin compile errors.
- [ ] `odin test` passes for `src/wm`, `src/config`, `src/anim`, and `src/scene`.
- [ ] All milestone self-tests that can run in your environment pass with exit code 0 and `[self-test] PASS`.
- [ ] New screenshot outputs were visually inspected.
- [ ] New files use UTF-8 (no BOM) + LF; shell scripts are executable in git.
- [ ] `DESIGN.md` and `README.md` updated; `THIRD_PARTY_NOTICES` updated for any new vendored XML.
- [ ] PR description states what was tested and explicitly calls out anything untested (e.g. real-hardware TTY/KMS).
