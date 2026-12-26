# tessera

**tessera** — *tessera*（ラテン語で「モザイクタイルの一片」）。小さな矩形が組み合わさってひとつの空間をつくる、オープンソースの Wayland タイリングコンポジターです。

- リポジトリ: <https://github.com/Keychrom/tessera>
- ライセンス: **MIT**
- 言語・描画: **Odin** ＋ **OpenGL ES 3（GLSL ES 3.00）**（C シム最小限併用）
- 設計の正本: [`DESIGN.md`](./DESIGN.md)
- 貢献ガイド（英語）: [`CONTRIBUTING.md`](./CONTRIBUTING.md)

> **Status: M10（`wp_viewporter` クロップ／スケーリング・`[display] scale` の分数スケール設定・最小化と最大化／フルスクリーンショートカット・インタラクティブリサイズ）＋ M9（`wp_presentation-time`・整数／分数 HiDPI・`xdg-shell` 最大化／フルスクリーンと min/max サイズ制約）＋ M8（`ext_session_lock_v1` セッションロック・`wl_data_device` ドラッグ＆ドロップ・公開貢献規程 `CONTRIBUTING.md`）＋ M7（サーバーサイドカーソル・`xdg_activation_v1`・TTY セッション／インストール整備）＋ M6（`zwp_linux_dmabuf_v1` dmabuf 取り込み）＋ M5（2パス FBO シェーダー・空間カメラ Overview・Layout_Edit・Grid）＋ M4（TTY バックエンド実装・ビルド／診断確認済み、実機未検証）＋ Waybar・Quickshell 対応 — まだ開発初期**
> 既存の Wayland セッション内に `tessera` の窓を開き、その中で複数の `foot` がマスター／スタック・BSP・モノクル・Grid のツリー配置で並び、スプリングによる位置・サイズ補間・モード操作・ポップアップ表示に加えて、TOML 設定ファイルのライブリロード（`[display] scale` の分数スケールを含む）、layer-shell（外部パネル・壁紙）、クリップボードとプライマリセレクション・DND、サブサーフェス合成、`text-input-v3` ＋ `input-method-v2` による fcitx5 日本語入力、M5 の 2 パス FBO シェーダー効果・`Alt+V` の Overview・`Alt+L` の Layout_Edit・`Alt+G` の Grid、M6 の `zwp_linux_dmabuf_v1` GPU 取り込み、M7 のサーバーサイドカーソルと `xdg_activation_v1`、M8 のセッションロック、M9 の `wp_presentation-time` と `xdg-shell` 最大化・フルスクリーンに加え、M10 の `wp_viewporter` による標準的なクロップ／分数スケール描画、`Alt+F`／`Alt+X`／`Alt+Z`／`Alt+U` の窓状態操作と `Alt`＋右ドラッグ／`xdg_toplevel.resize` のインタラクティブリサイズが動く段階です。**日常の実用環境で使える状態ではありません**。`--backend tty` による TTY 直接起動（libseat + DRM atomic + GBM + libinput）を実装しましたが、開発環境が WSL（実 DRM コネクタ・物理入力なし）のため **実機 TTY 上の動作は未検証**です。dmabuf のタイル化 modifier／マルチプレーン YUV・`wl_drm`・XWayland・`xdg_toplevel.move` は未対応です。

---

## English Summary

`tessera` is an experimental Wayland tiling compositor built from scratch in **Odin** with an **OpenGL ES 3** renderer.
It does **not** use `wlroots` or `Smithay`: protocol semantics, SHM surface management, compositing, window management, and keybinding policy are written in-house, while low-level C libraries (`libwayland-server`, `libwayland-client`, `libwayland-egl`, `EGL`/`GLESv2`, `libxkbcommon`) are used as thin plumbing shims.

### Milestone M2 (Tiling & Springs, on top of M1)

- Runs inside an existing Wayland session (`XDG_RUNTIME_DIR` / `WAYLAND_DISPLAY`) as a regular `xdg_toplevel` window backed by `wl_egl_window` + EGL/GLES3.
- Exposes its own Wayland socket with `wl_compositor` (v4), `wl_output` (v3), `wl_seat` (v7, keyboard + pointer), `wl_shm` (internal `libwayland-server`), `xdg_wm_base` (v5, with ping/pong liveness check), `zxdg_decoration_manager_v1` (client-side decoration), `wl_subcompositor` (v1, sync/desync subsurfaces), `zwlr_layer_shell_v1` (v5), `wl_data_device_manager` (v3), `zwp_primary_selection_device_manager_v1` (v1), and `zwp_linux_dmabuf_v1` (v3, ARGB8888/XRGB8888 with `DRM_FORMAT_MOD_LINEAR`), and `xdg_activation_v1` (v1).
- **Container tree (`src/wm/tree.odin`)**: pure Odin binary tree with `Split_Dir` (`Horizontal` / `Vertical`) and `ratio` per branch, removal collapsing, directional focus (`focus_in_direction`), tree move/swap (`tree_move_focused` / `tree_swap_leaves`) and subtree ratio resizing (`tree_resize_focused`).
- **Layouts**: `Master_Stack` (default, `master_ratio` adjustable), `Monocle` (`Alt+M`), pure-tree **BSP** (`Alt+B`), and **Grid** (`Alt+G`, near-square row-major cells).
- **M5 additions**: 2-pass offscreen FBO compositing with rounded-corner SDF mask, optional 9-tap blur and open-fade (`[effects]` section, `enabled = false` falls back to direct 1-pass blitting); spatial `Camera` (`src/scene/camera.odin`) with inverse-transform pointer mapping and spring-animated `Overview` (`Alt+V`); branch-ratio `Layout_Edit` mode (`Alt+L`); four mode colors (Normal cyan, Move_Resize amber, Overview violet, Layout_Edit green).
- **Modal operation**: `Normal` mode (cyan focus border) and `Move_Resize` mode (amber border, 3px) managed by a pure state machine (`resolve_mode_binding`). Plain `hjkl`/arrows swap/move the focused window; `Shift+hjkl` resizes splits.
- **Springs**: logical geometry commits immediately, while rendered rectangles are interpolated by 4 independent springs per window (`spring_x/y/w/h`). Position springs use `stiffness=300, damping=32` (brisk, near-critically damped) and size springs use `stiffness=170, damping=28` (gentler to reduce text distortion).
- **Popups**: `xdg_popup` surfaces (with `xdg_positioner` anchor/gravity/offset and `reposition`) are composited above tiling toplevels. Clicking outside a popup sends `xdg_popup.popup_done` to dismiss it.
- **Pointer routing**: hit-tests windows in screen space (popups first, then toplevels) and forwards surface-local coordinates, button events, and scroll (`axis` converted back from `value120` to `wl_fixed_t`).

### Milestone M3a (Config, Layer-shell, Clipboard)

- **TOML config (`src/config/config.odin`)**: pure Odin TOML-subset parser with line-numbered errors and range validation. Searches `$XDG_CONFIG_HOME/tessera/config.toml` → `~/.config/tessera/config.toml` → `/etc/xdg/tessera/config.toml` (or `--config <path>`). Live reload via 400 ms mtime watch and `SIGHUP`; invalid files are rejected while keeping the previous config.
- **Layer-shell (`c_shim/layer_shell.c` + `src/wm/layer_shell.odin`)**: `zwlr_layer_shell_v1` (`background`, `bottom`, `top`, `overlay`) with anchor-based sizing, exclusive zones (`set_exclusive_zone` shrinks the tiling usable area), margins, keyboard interactivity, initial `configure`/`ack_configure` gating, and explicit layer stacking.
- **Clipboard & primary selection (`c_shim/data_shim.c`)**: `wl_data_device` and `zwp_primary_selection` selection ownership, MIME offer lists, `receive` fd passing, cancellation on new owner, replay to newly created devices, and keyboard-focus routing. Drag-and-drop is out of scope.

### Keybindings (inside the nested tessera window)

| Mode | Binding | Action |
| --- | --- | --- |
| Normal | `Alt+Enter` | Spawn `foot` |
| Normal | `Alt+Q` | Send close request to focused window |
| Normal | `Alt+J` / `Alt+K` | Cycle focus to next / previous mapped window |
| Normal | `Alt+Left/Right/Up/Down` | Directional focus (geometry-based) |
| Normal | `Alt+M` | Toggle `Monocle` (returns to `Master_Stack`) |
| Normal | `Alt+B` | Toggle `BSP` (returns to `Master_Stack`) |
| Normal | `Alt+G` | Toggle `Grid` (returns to `Master_Stack`) |
| Normal | `Alt+F` | Toggle `fullscreen` on focused window (`FULLSCREEN` state) |
| Normal | `Alt+X` | Toggle `maximized` on focused window (`MAXIMIZED` state; `X` uppercase also works) |
| Normal | `Alt+Z` | Minimize focused window (removes leaf from tile tree, moves focus to next window) |
| Normal | `Alt+U` | Restore most recently minimized window back into the tile tree |
| Normal | `Alt` + Right mouse drag (`0x111`) | Interactive resize of focused/hit window via nearest split ratio (`Esc` or button release ends) |
| Normal | `Alt+V` | Enter `Overview` (camera zooms out, violet border, non-selected windows dimmed) |
| Overview | `H` / `J` / `K` / `L` or arrows (no Mod) | Move selection highlight between windows (client keyboard focus stays put) |
| Overview | `Enter` / `Alt+V` / Left click | Confirm selection, focus that window, and return camera to 1x (`Normal`) |
| Overview | `Esc` | Cancel Overview and restore focus to the window selected before entering |
| Normal | `Alt+L` | Enter `Layout_Edit` mode (green border) |
| Layout_Edit | `H` / `L` (or Left / Right) | Shrink / grow horizontal split (`master_ratio` or BSP branch ratio) |
| Layout_Edit | `K` / `J` (or Up / Down) | Grow / shrink vertical split |
| Layout_Edit | `Esc` / `Enter` / `Alt+L` | Exit `Layout_Edit` mode (back to `Normal`) |
| Normal | `Alt+R` | Enter `Move_Resize` mode (amber border) |
| Move/Resize | `H` / `J` / `K` / `L` or arrows (no Shift) | Move/swap focused window in that direction |
| Move/Resize | `Shift+H` / `Shift+L` (or arrows) | Shrink / grow horizontal split (`master_ratio` in Master_Stack) |
| Move/Resize | `Shift+K` / `Shift+J` (or arrows) | Grow / shrink vertical split |
| Move/Resize | `Esc` / `Enter` / `Alt+R` | Exit `Move_Resize` mode (back to cyan border) |
| 共通（nested / TTY） | `Ctrl+Alt+Q` | コンポジターを終了（TTY では CRTC・VT を復帰） |
| 共通（TTY のみ） | `Ctrl+Alt+Esc` / `Ctrl+Alt+Backspace` | 緊急終了（CRTC・VT 復帰） |
| 共通（TTY のみ） | `Ctrl+Alt+F1`〜`F12` | `libseat_switch_session` で VT セッション切替 |

### Automated self-test

```bash
./build/tessera --socket tessera-selftest --self-test --spawn-foot
```

The self-test starts 3 `foot` instances and verifies container-tree leaves and Master_Stack mapping, keyboard delivery, spring interpolation toward Monocle targets, `Alt+B` BSP switching, `Move_Resize` entry (`Alt+R`), resize/move actions and `Esc` exit, popup mapping + outside-click dismissal via `tests/popup_client.c` (`popup_done`, exit code 0), `Alt+Q` closing one window (leaving 2 toplevels and 2 tree leaves), and clean shutdown (socket removed, no leftover processes, exit code 0).

### Milestone M6 (GPU dmabuf import)

- **`zwp_linux_dmabuf_v1` (v3, `c_shim/dmabuf_shim.c`)**: supports both async `create` (with `created`/`failed` events) and v2 `create_immed`, plus v3 `modifier` events. Advertises only `DRM_FORMAT_ARGB8888` and `DRM_FORMAT_XRGB8888` with `DRM_FORMAT_MOD_LINEAR` (single-plane only).
- **GPU zero-copy import**: on `wl_surface.commit`, dmabuf-backed `wl_buffer`s are imported via `eglCreateImageKHR` (`EGL_LINUX_DMA_BUF_EXT`) and bound to a GLES2 texture with `glEGLImageTargetTexture2DOES`. The dmabuf `wl_buffer` is kept referenced until the next commit replaces it so texture-backed memory cannot be overwritten by the client.
- **Fallbacks and flags**: if EGLImage import is unavailable, a CPU `mmap` copy fallback uploads via `glTexImage2D` (LINEAR only). `Y_INVERT` flags are handled via texture UV flipping (`scene.tex_uv_rect`), applied to both 2-pass FBO and 1-pass direct paths.
- **Spec-compliant validation**: unsupported modifiers on `create` emit the non-fatal `failed` event (and `INVALID_WL_BUFFER` on `create_immed`); bad fourcc, interlaced flags, bad dimensions/stride/plane count raise fatal protocol errors; plane fds passed to `add` are always closed (including on errors).

### Milestone M7 (Server-side cursor, `xdg_activation_v1`, session install)

- **Server-side software cursor (`c_shim/cursor_shim.c`)**: `wl_pointer.set_cursor` now enforces surface-role rules (only brand-new `wl_surface` or existing cursor surfaces, `TS_ROLE_CURSOR = 6`; assigning another role posts a fatal `wl_surface` protocol error) and tracks hotspot `(hx, hy)`. Cursor surfaces are committed through their own path, uploaded as premultiplied ARGB textures, and drawn last on screen at `(ptr_x - hx, ptr_y - hy)`. Passing `NULL` (or hovering background / another client without a cursor set) falls back to a built-in 24×24 arrow cursor (`src/scene/cursor_arrow.odin`).
- **`xdg_activation_v1` v1 (`c_shim/activation_shim.c`)**: vendored `protocols/xdg-activation-v1.xml` (staging interface name `xdg_activation_v1` without `z_`). `get_activation_token` issues 128-bit `/dev/urandom`-backed hex tokens delivered via `done`; `commit` twice or `set_*` after `commit` raises `ALREADY_USED`. `activate` consumes a token once, ignores unknown/consumed tokens non-fatally, and focuses mapped toplevels via the normal compositor focus path (keyboard focus included). Token objects can be destroyed after `done` without invalidating the token.
- **Session wrapper and installer**: `assets/tessera-session` (`--backend tty` launcher with Wayland desktop env vars) and `scripts/install.sh` (installs `/usr/local/bin/tessera`, `/usr/local/bin/tessera-session`, and `/usr/share/wayland-sessions/tessera.desktop`; supports `PREFIX` / `DESTDIR` / `SESSION_DATADIR`). TTY operation on real hardware is still untested.

### Milestone M8 (`ext_session_lock_v1`, drag-and-drop, `CONTRIBUTING.md`)

- **`ext_session_lock_v1` v1 (`c_shim/session_lock_shim.c`, `protocols/ext-session-lock-v1.xml`)**: vendored staging XML (no `z_` prefix on interface names). `lock()` latches the session immediately: normal toplevels, popups, layer-shell surfaces, IME popups, DND icons, and compositor cursors are excluded from rendering and normal focus. Once the first locked frame is presented (`ts_session_lock_after_present`), the `locked` event is sent. `unlock_and_destroy` (after `locked`) is the only path that clears a confirmed lock; `destroy` after `locked` posts `invalid_destroy`, `unlock_and_destroy` before `locked` posts `invalid_unlock`. If the lock client disconnects after `locked`, the session stays locked (solid-color fallback plus any surviving lock surfaces) and a new client can take over via `lock()`.
- **Lock surfaces (`TS_ROLE_LOCK = 7`)**: require a roleless surface with no previously attached/committed buffer (`already_constructed`, `role`, `duplicate_output` errors enforced) and send `configure(serial, out_w, out_h)`. Before the first `ack_configure`, committing raises `commit_before_first_ack`; null-buffer commits raise `null_buffer`; wrong dimensions raise `dimensions_mismatch`; unknown ack serials raise `invalid_serial`. Lock surfaces receive keyboard focus and are drawn fullscreen at `(0, 0)`. Keyboard unlock input is routed directly to lock-surface keyboards (`ts_keyboard_send_key_direct`, bypassing IME). Previous keyboard focus is restored on unlock.
- **`wl_data_device` drag-and-drop (`c_shim/data_shim.c`)**: implements `start_drag` (v1) plus v3 action negotiation (`wl_data_source.set_actions`, `wl_data_offer.set_actions`, `source_actions` / `action` events, `drop` / `dnd_drop_performed` / `dnd_finished` / `finish`). Reused sources (`set_selection` then `start_drag` or vice versa) are rejected with `WL_DATA_DEVICE_ERROR_USED_SOURCE`; icon surfaces with an existing role get `WL_DATA_DEVICE_ERROR_ROLE`; `offer.finish` before drop gets `WL_DATA_OFFER_ERROR_INVALID_FINISH`. DND icon surfaces (`TS_ROLE_DND_ICON = 8`) follow `wl_surface.offset` and draw below the cursor. Leaving the origin or moving between targets sends `leave` / `enter` (with `data_offer` + MIME `offer` + `source_actions` emitted *before* `enter`). Right-click, origin/source destruction, dropping outside any target, or starting session lock cancels the drag with `cancelled`.
- **Pure policy and tests**: action negotiation and lock visibility/focus rules live in `src/scene/lock_dnd_policy.odin` (tested in `lock_dnd_policy_test.odin`). `CONTRIBUTING.md` documents architecture rules, testing requirements, and an 8-step protocol implementation checklist.

### Milestone M9 (`wp_presentation-time`, HiDPI/fractional scale, `xdg-shell` states & size hints)

- **`wp_presentation` (v2)**: `clock_id = CLOCK_MONOTONIC`, per-surface feedback queue with `sync_output`, `presented` (monotonic `seq`, `VSYNC` kind, refresh period derived from output mHz) and `discarded` for replaced or NULL-buffer commits.
- **HiDPI & fractional scale**: integer `buffer_scale` buffers are uploaded at native pixel size (no CPU downsampling) and scaled in UV space to their logical rectangle; `wp_fractional_scale_v1` v1 advertises `preferred_scale` (120ths) and rounds surface logical size accordingly.
- **`xdg-shell` states & hints**: `set_min_size`/`set_max_size` double-buffered and validated (`invalid_size`), `set_maximized`/`set_fullscreen` mutually exclusive with exclusive state masks (`MAXIMIZED` or `FULLSCREEN`, `TILED_*` for normal windows), tiered draw order (fullscreen above normal/maximized windows, below popups), and size-hint clamping.

### Milestone M10 (`wp_viewporter`, `[display] scale`, minimize/restore, interactive resize)

- **`wp_viewporter` (v1, `c_shim/viewporter_shim.c`)**: `set_source` (24.8 fixed point, normalized into texture UVs in both 2-pass FBO and direct paths) and `set_destination` with double-buffered commit promotion. Protocol errors implemented and tested: `viewport_exists` (0), `bad_value` (0), `bad_size` (1, non-integer source size without destination), `out_of_buffer` (2), `no_surface` (3). Clients that survive without attaching on a viewport-only commit keep their current buffer and crop via tracked `content_present` / `base_buf_w/h` metadata (tessera releases `current_buffer` after texture upload).
- **`[display] scale` (1.0–4.0)**: TOML config with live reload. `scene.output_scale_plan` maps `scale` to integer `wl_output.scale = ceil(scale)` and `preferred_frac_120 = round(scale*120)` (e.g. `1.5` → `wl_scale=2`, `preferred_scale=180`), re-broadcasts `preferred_scale` to existing fractional-scale objects and `scale`/`mode` to `wl_output` resources. TTY DRM modes also feed `ts_server_set_refresh_mhz` so `wp_presentation` reports a matching `refresh_ns`.
- **Minimize, restore, fullscreen, maximize**: `xdg_toplevel.set_minimized` (and `Alt+Z`) removes the window from the tile tree and skips it in rendering and pointer hit-testing; `Alt+U` re-inserts it next to the focused window. `Alt+F` toggles fullscreen and `Alt+X` toggles maximize through the same `configure` state machinery as client requests.
- **Interactive resize (`src/wm/interactive_resize.odin`)**: triggered by `xdg_toplevel.resize` or `Alt`+right-drag. Computes clamped target size from drag delta and resize edges (`resize_target_from_drag`, clamped to min/max hints) and maps it onto tile splits (`master_ratio` in `Master_Stack`, nearest Horizontal/Vertical branch ratios in `BSP` via `tree_apply_focused_target_size`). Ends on button release or `Esc`.

### Known limitations (updated at M10)

- **dmabuf scope**: `zwp_linux_dmabuf_v1` is advertised at v3 (no v4 `dmabuf_feedback`), LINEAR modifier only, and only for `ARGB8888`/`XRGB8888` single-plane buffers. Tiled/compressed modifiers, YUV multi-plane formats, and legacy `wl_drm` are **not supported**. NVIDIA proprietary drivers, multi-GPU, and HDR remain out of scope. Real TTY/KMS operation on physical GPUs is still untested in our WSL environment.
- **SHM fallback & scaling**: SHM pixels are copied into CPU memory on commit and uploaded via `glTexImage2D`, then released on the compositor side after upload (`current_buffer` is dropped; `content_present` and `base_buf_w/h` track the active content). Size interpolation scales the last committed texture until the client's new size commits.
- **Fractional scaling model**: canonical fractional-scale clients should use `wp_fractional_scale_v1` **together with `wp_viewporter`** (or integer `buffer_scale`). Legacy `wl_output.scale` only carries an integer (`ceil(scale)`), and surfaces using fractional scale without `wp_viewporter` fall back to internal logical-size rounding of the attached buffer. Output scale is global to the single advertised output (no per-monitor scale switching yet).
- **Cursor scope**: cursor surfaces are rendered with software compositing on the GPU framebuffer (not a hardware KMS cursor plane); hotspot scaling is 1:1 logical pixels. Only the client under the pointer can keep its cursor active, and the cursor reverts to the fallback arrow over background or another client's window until that client calls `set_cursor`.
- **Activation scope**: `xdg_activation_v1` tokens do not expire on a timer yet (bounded ring of 128 outstanding tokens) and accept any caller holding a valid token regardless of the requesting `set_surface` / `set_app_id` fields.
- **Unimplemented / partial**: `xdg_toplevel.move` (interactive floating move), taskbar/minimized-window switcher UI, XWayland, and blur-behind (current blur is a 9-tap blur of the window content itself). `wp_presentation.presented` timestamps are frame-completion times rather than hardware page-flip timestamps.

---

## 日本語の説明

### tessera とは

wlroots も Smithay も使わず、Wayland プロトコルの意味論・合成レンダラ・ウィンドウ管理・空間表現を自分たちの設計で組み上げるコンポジターです。
「配管（ソケット通信やドライバ窓口）」だけを薄い C シム経由で借り、その上の「振る舞い（窓の配置・バネの動き・カメラ・シェーダー・モード操作）」はすべて自前で書きます。

### 現在動く範囲（M2＋M3a）

- **コンテナツリーと 3 種のタイル配置**: `src/wm/tree.odin` に純粋な Odin の二分木コンテナを実装。窓の挿入（フォーカス中の葉を分割）、削除（親ブランチを畳んで兄弟を昇格）、方向フォーカス、木内の入れ替え・リサイズができます。レイアウトはマスター／スタック（初期値 `master_ratio=0.58`）、モノクル（`Alt+M`）、BSP（`Alt+B`）を切り替えられます。
- **モード状態機械（通常＋移動／リサイズ）**: 通常モードは水色の枠線、`Move_Resize` モードは琥珀色（3px）の枠線で「今どのモードか」を視覚的に示します。`Move_Resize` モード中はコンポジターがキーを捕捉するため、誤ってアプリ側へショートカットが流れません。
- **バネ物理による見た目の補間**: 論理配置は即座に確定し、描画位置・サイズだけをスプリング（`stiffness`／`damping`）で補間します。位置は強め（`300, 32`）にして素早く追従させ、サイズは控えめ（`170, 28`）にして文字の歪みを抑えます。
- **ポップアップ表示と外側クリック解除**: `xdg_positioner` の anchor / gravity / offset に従って計算した座標へ `xdg_popup` を最前面に重ねて描画します。`reposition` にも対応し、ポップアップ外の左クリックで `popup_done` を送って閉じます。
- **ポインタのルーティング**: 画面上の見た目の矩形（スプリング中の位置を含む）でヒットテストを行い、ポップアップを優先しつつサーフェスローカル座標に変換して `enter` / `motion` / `button` / `axis` を送ります。
- **TOML 設定とライブリロード（M3a）**: `gap`、`master_ratio`、`layout`、バネの `stiffness` / `damping`、`enabled`（アニメーション切替）、`border_width`、`focus_border_color`、`modifier.key`（`Alt` / `Super`）、`[[bindings]]` の `spawn` を設定ファイルから変更できます。保存の監視（400ms 間隔の mtime チェック）と `SIGHUP` で再読込し、構文エラーや値域外（例: `gap = 9999`）のときは前の設定を維持します。
- **M5（2パス FBO・空間カメラ Overview・Grid・Layout_Edit）**: 窓ごとに一度オフスクリーン FBO へ描いてから専用シェーダーで画面へ合成する 2 パス描画（SDF 角丸・任意の 9 タップブラー・open 時のフェード＆スケール）を追加しました。`[effects] enabled = false` にすれば従来の直接 1 パス描画だけになります。`Alt+V` の Overview ではカメラが引いて全窓を俯瞰し、非選択窓を少し暗くして選択中の窓を紫の枠線で強調します（`hjkl`／矢印で選択移動、`Enter`／クリック／`Alt+V` で確定、`Esc` でキャンセル）。`Alt+L` の Layout_Edit では緑の枠線が付き、`h/j/k/l`（修飾キーなし）で分割比率を直接編集できます。`Alt+G` で Grid（近方形の格子配置）とマスター／スタックを切り替えられます。 `waybar` などの外部バーや壁紙クライアント向けに `zwlr_layer_shell_v1` を実装しています。4 レイヤー（`background` / `bottom` / `top` / `overlay`）、アンカー指定のサイズ決定、`set_exclusive_zone` によるタイル用の利用可能領域（usable area）の縮小、初回 `configure` と `ack_configure` の同期に対応しています。layer 窓はタイルツリーに入りません。
- **M6（GPU dmabuf 取り込み `zwp_linux_dmabuf_v1`）**: dmabuf ベースの `wl_buffer` をコンポジターで受け取り、`eglCreateImageKHR`（`EGL_LINUX_DMA_BUF_EXT`）→ `glEGLImageTargetTexture2DOES` で GLES テクスチャへゼロコピー取り込みします（非対応環境では `mmap` コピーにフォールバック）。v3 プロトコル（`create`／`create_immed`・`modifier` イベント）を公開し、フォーマットは `ARGB8888`／`XRGB8888`、修飾子は `LINEAR` のみを広告します。`Y_INVERT` フラグの上下反転補正や、非対応 modifier の非致命 `failed` 通知・不正パラメータのプロトコルエラー拒否も実装しています。タイル化 modifier・YUV マルチプレーン・旧 `wl_drm` は未対応です。
- **M7（サーバーサイドカーソル・`xdg_activation_v1`）**: `wl_pointer.set_cursor` で指定されたカーソルサーフェスを専用ロール（`TS_ROLE_CURSOR = 6`）で追跡し、hotspot を考慮した位置に最前面のソフトウェアカーソルとして描画します。NULL カーソルや未対応領域上では内蔵の白黒矢印カーソルに切り替わります。`xdg_activation_v1` による外部アプリからのフォーカス昇格（トークン使い捨て・推測困難なランダム鍵）にも対応しました。
- **M10（`wp_viewporter`・分数スケール設定・最小化／最大化・インタラクティブリサイズ）**: `wp_viewporter`（v1）を実装し、クライアントが指定した `set_source` の切り出し矩形をテクスチャ UV で切り出して `set_destination` の論理サイズへ描きます（2パス FBO・1パス直描きともに対応）。`~/.config/tessera/config.toml` の `[display] scale`（`1.0`〜`4.0`、例 `1.5`）をライブリロードで変更すると、`wl_output.scale`（整数切り上げ）と `wp_fractional_scale_v1` の `preferred_scale`（120 分率）と `wl_output` のモード解像度が一括で更新されます。`Alt+F` でフルスクリーン、`Alt+X` で最大化、`Alt+Z` で最小化（タイルツリーから葉を外して他窓へフォーカス）、`Alt+U` で直近の最小化窓を復帰できます。`Alt`＋右ドラッグや `xdg_toplevel.resize` によるインタラクティブリサイズは、min/max ヒントでクランプした目標サイズをスプリット比率（Master_Stack の `master_ratio` や BSP の最寄り分割）に反映して滑らかに配置を変えます。
- **コピペ・プライマリセレクション（M3a）**: `wl_data_device`（`text/plain` 等）と `zwp_primary_selection`（中クリック貼り付け用）の両方に対応し、通常のテキストクリップボード操作が動きます（ドラッグ＆ドロップは未対応）。

### ライセンスと参考実装のルール

- 本プロジェクトのコードは **MIT** で公開します。
- GPL-3.0 のコンポジター（`LieraOS/odin-compositor`、niri など）の**コードの複製・翻訳・移植は行いません**。公開されている設計思想や失敗の知見のみを参考にし、仕様の正典は [wayland.app](https://wayland.app/protocols/) を使います。
- プロトコル XML を同梱した場合は `THIRD_PARTY_NOTICES` に著作権表示を記載します。

---

## 対象環境と依存パッケージ（Arch Linux / Mesa GPU）

開発の主戦場は Linux の Mesa 系 GPU（AMD Radeon / Intel）です。NVIDIA・マルチ GPU・HDR は初期スコープ外です。

Arch Linux での依存導入例:

```bash
sudo pacman -S --needed base-devel clang pkgconf wayland wayland-protocols \
  libdrm mesa libxkbcommon seatd libinput libudev

# Debian / Ubuntu 系のビルド依存例:
# sudo apt install build-essential clang pkgconf wayland-protocols libwayland-dev \
#   libdrm-dev libgbm-dev libegl1-mesa-dev libgles2-mesa-dev libxkbcommon-dev \
#   libseat-dev libinput-dev libudev-dev foot waybar

# 動作確認用クライアント
sudo pacman -S --needed foot wayland-utils
```

Odin コンパイラが必要です。公式配布（<https://odin-lang.org/>）または Arch の信頼できるパッケージ（`odin-bin` 等）をインストールしてください（同名の別ソフトウェアに注意）。

## ビルドと実行（M2 nested）

```bash
./build.sh

# 既存の Wayland セッション内で起動し、1.2秒後に foot を1枚自動起動する
./build/tessera --socket tessera-0 --spawn-foot
```

起動すると標準出力に `WAYLAND_DISPLAY=<ソケット名>` が表示されます。ネスト窓の中にマウスカーソルを入れてクリックすると、親コンポジター経由でキーボードフォーカスが当たり、上表の `Alt` キーバインドが使えます。

別のターミナルから、公開されたソケット上の global や手動でアプリを起動して確認できます。

```bash
WAYLAND_DISPLAY=tessera-0 wayland-info
WAYLAND_DISPLAY=tessera-0 foot
```

`foot` を追加で起動するとコンテナツリーに葉が追加され、タイルが分割されます。ネスト窓を閉じるか `Ctrl+C`（SIGINT）で `tessera` が終了し、ソケットファイルも削除されます。

### 自動セルフテスト（M2 検証）

手動操作なしで、`foot` 3枚のマッピング・ツリー配置・スプリング補間・`Move_Resize` モードの入退出と移動／リサイズ・`xdg_popup` の表示と外側クリックでの `popup_done` 解除・`Alt+Q` による閉窓・終了処理を一通り検証できます。

```bash
./build/tessera --socket tessera-selftest --self-test --spawn-foot
# 末尾に [self-test] PASS と表示され、正常終了（exit code 0）します
```

デバッグ用に、指定時刻（経過ミリ秒）またはポップアップ表示直前に画面を PPM 画像として保存する `--dump-at-ms <ms> --dump-frame <out.ppm>` / `--dump-popup <out.ppm>` オプションも用意しています。

### WSLg で動かす場合の注意

Windows の WSL2（WSLg）上でもローカルビルド＋実行確認ができます。

- `XDG_RUNTIME_DIR=/mnt/wslg/runtime-dir WAYLAND_DISPLAY=wayland-0` を指定して起動します。
- 環境によって Mesa EGL がソフトウェアレンダリング（llvmpipe）にフォールバックするため、次の環境変数を指定すると確実です（実行速度は CPU 依存です）。
  - `LIBGL_ALWAYS_SOFTWARE=1`
  - `LIBGL_DRIVERS_PATH=/usr/lib/x86_64-linux-gnu/dri`

### 単体テスト

WM のコンテナツリー・配置関数・モード状態機械・キーバインド判定とスプリング物理はシステムライブラリに依存しない純粋な Odin コードなので、それぞれ個別にテストできます。

```bash
mkdir -p build
odin test src/wm -out:build/test-wm
odin test src/anim -out:build/test-anim
odin test src/config -out:build/test-config
odin test src/scene -out:build/test-scene
```

## 設定ファイル（M3a で実装）

- 形式: **TOML**（純粋 Odin のパーサ。サブセット仕様の詳細は `src/config/config.odin`）
- 読み込み順: `--config <path>` の指定 → `$XDG_CONFIG_HOME/tessera/config.toml` → `~/.config/tessera/config.toml` → `/etc/xdg/tessera/config.toml` → 内蔵デフォルト
- ライブリロード: ファイル編集保存（400ms ごとの mtime 監視）または `pkill -HUP tessera` で即座に反映。構文ミス・値域外は行番号付きエラーを出して前の設定を維持します。
- サンプル: [`examples/config.toml`](./examples/config.toml)

### M3a の自動セルフテスト

```bash
./build/tessera --socket tessera-m3test --config /tmp/tessera-m3.toml --m3-test
```

`--m3-test` はライブリロード（正常値の反映と不正値の拒否）・layer-shell パネルと背景のマッピングと排他ゾーン適用・クリップボードおよびプライマリセレクションの送受信（`tests/m3_client.c` を使用）を自動検証し、全て成功すると `[self-test] PASS` を出して終了します（`--config` のパスは既存ファイルでなくても構いません）。

### M3b の自動セルフテスト（サブサーフェス・IME）

```bash
# 擬似 IME（fake-im）を使った自己完結テスト
./build/tessera --socket tessera-m3btest --m3b-test

# 実際の fcitx5 + mozc を使うテスト（別途 fcitx5・mozc のインストールと mozc プロファイル設定が必要）
./build/tessera --socket tessera-m3bfc --m3b-test --fcitx --dump-frame /tmp/m3b-frame.ppm
```

`--m3b-test` は、子サーフェスの位置・サイズ・バッファが親の `foot`／タイルツリーとは別に合成されること（subsurface）、`text_input_v3` クライアントが `enter` → `preedit_string` → `commit_string` を正しく受け取ること、そして `zwp_input_popup_surface_v2` で表示される IME 候補窓がカーソル位置の下に描画されることを検証します。

`--fcitx` を付けた場合は `TESSERA_FCITX5_ROOT`（未指定時は `$HOME/.tessera-dev/fcitx5-root`）に展開された fcitx5 を起動し、mozc へ切り替えたうえで `konnichiha` をキー入力します。変換候補窓を表示した後に `Space` → `Return` で確定し、`TI_PREEDIT` と `TI_COMMIT_STRING` が記録されれば `[self-test] PASS` で終了します（fcitx5-mozc は `/proc/<pid>/exe` で `mozc_server` のパスを検証するため、実環境で `fcitx5` をパッケージから直接実行している場合は `TESSERA_FCITX5_ROOT=/usr` 等が利用できます）。

M3b の対応内容：
- **サブサーフェス（`c_shim/subsurface_shim.c`・`src/wm/subsurface.odin`）**: `wl_subcompositor` v1、既定の sync モードと `set_desync`・`set_sync`、`set_position`（sync 時は親 commit に反映を保留）、`place_above`／`place_below` による兄弟順序、親 commit に伴う入れ子 subsurface の昇格。タイルツリーには挿入せず、親サーフェスの座標に追従して重ね描きします。
- **日本語 IME（`c_shim/ime_shim.c`）**: `zwp_text_input_manager_v3`／`zwp_text_input_v3`（`enable`・`disable`・周辺テキスト・カーソル矩形・`commit`／`done`）、`zwp_input_method_v2`（`activate`／`deactivate`／`done`、`grab_keyboard` によるキー委譲、サーバーが送った `done` 数と一致する serial の `commit` のみ適用）、`zwp_virtual_keyboard_v1`（IM 側で処理しないキーを仮想キーボード経由でアプリへ返す経路。サーバーのキーマップを共有）、`zwp_input_popup_surface_v2`（IME ポップアップサーフェスをカーソル矩形の下に配置して描画）。
- `wl_buffer` の破棄リスナーを追加し、クライアントが破棄済みのバッファを `current_buffer` が指し続けてクラッシュしないように修正しています。

### M5 の自動セルフテストと設定（2パス FBO・Overview・Grid・Layout_Edit）

```bash
./build/tessera --socket tessera-m5test --m5-test
```

`--m5-test` は `foot` を 4 枚起動して以下を自動検証し、すべて通ると `[self-test] PASS` を出力して終了します（検証用の PPM 画像を `/tmp/m5_1_effects.ppm`・`/tmp/m5_1b_blur.ppm`・`/tmp/m5_2_overview.ppm`・`/tmp/m5_3_grid.ppm`・`/tmp/m5_4_layout_edit.ppm`・`/tmp/m5_5_no_effects.ppm` に保存します）。

- `[effects]` 有効時に 2 パス FBO 描画経路が使われること（ブラー有効・無効の両方）と、無効時に直接 1 パス描画へフォールバックすること
- `Alt+V` → Overview 入場、カメラズームのバネ収束、逆変換 `screen_to_world_pt` の一致、`hjkl` での選択移動、`Enter` での確定とズーム 1 倍への復帰
- `Alt+G` で Grid レイアウトに切り替わり、2×2 の格子配置が得られること
- `Alt+L` で Layout_Edit モード（緑枠）に入り、`l` で分割幅が変化し、`Esc` で抜けられること

設定例（`~/.config/tessera/config.toml`）:

```toml
[general]
layout = "master_stack"   # "master_stack" | "bsp" | "monocle" | "grid"

[effects]
enabled = true            # false で 2 パス効果をすべて切り、直接描画のみにする
corner_radius = 10        # 角丸半径 px (0..64)
blur = false              # 窓コンテンツの簡易 9 タップブラー（既定 false）
blur_strength = 4.0       # 0.5..16
open_fade = true          # 新規窓のフェード＆スケール補間
```

注意: 現状の `blur` は窓コンテンツ自体をぼかす簡易シェーダーであり、背後の窓や壁紙をぼかす blur-behind ではありません。また Overview では窓をワークスペース領域に収まるよう縮小表示するため、文字は縮小分だけ小さく表示されます。

### M6 の自動セルフテスト（dmabuf GPU 取り込み）

```bash
./build/tessera --socket tessera-m6test --m6-test
```

`tests/m6_dmabuf_client.c`（`memfd_create` によるテストパターン dmabuf）を 5 モード（`create`・`create_immed`・`Y_INVERT` 付き・未対応 modifier での `failed` 期待・不正 fourcc でのプロトコルエラー拒否）で同時起動し、少なくとも 3 窓が GPU（EGLImage）経路でテクスチャ化されたこと（`gpu_imports >= 3`）、2 パス FBO 描画・`[effects] enabled = false` の 1 パス直描き・Overview カメラのそれぞれで正しく描けることを検証して `[self-test] PASS` を出します。検証画像は `/tmp/m6_1_dmabuf_effects.ppm`・`/tmp/m6_2_dmabuf_no_effects.ppm`・`/tmp/m6_3_dmabuf_overview.ppm` に保存されます。

### M7 の自動セルフテスト（カーソル・role 違反拒否・`xdg_activation_v1`）

```bash
./build/tessera --socket tessera-m7test --m7-test
```

`tests/m7_client.c` を `cursor`・`roleerr`・`act` の 3 モードで起動します。合成ポインタ移動で `wl_pointer.enter` を発生させて 32×32 クライアントカーソル（hotspot `16,8`、そこにシアン目印）をセットし、描画結果 PPM の hotspot 位置がシアン・周辺がマゼンタであることをピクセル単位で確認します。続けて `roleerr` クライアントが `xdg_toplevel` サーフェスに対して `set_cursor` を呼びプロトコルエラーで拒否されること、5.5 秒後の `NULL` カーソルで内蔵フォールバック矢印へ切り替わり矢印の白塗り・黒輪郭ピクセルが確認できることを検証します。最後に `act` クライアントがトークン発行 → token object 破棄 → `activate` で別窓へキーボードフォーカスが移ること（`accepted=1`）、同じトークンの再利用と未知トークンがどちらも非致命で無視されること（`ignored=2`）を確認して `[self-test] PASS` を出します。画像は `/tmp/m7_1_client_cursor.ppm`・`/tmp/m7_2_fallback_cursor.ppm` に保存されます。

### M8 の自動セルフテスト（セッションロック・ドラッグ＆ドロップ）

```bash
./build/tessera --socket tessera-m8test --m8-test
```

`tests/m8_client.c` を `dndsrc`・`dnddst`・`dndbad`・`dndused`・`lock`・`lockcommit`・`locknull` の各モードで起動します。最初に `dndbad`（既に xdg_toplevel ロールを持つ surface を DND アイコンに指定）と `dndused`（`set_selection` で使った source を `start_drag` に再利用）がそれぞれ `ROLE`・`USED_SOURCE` プロトコルエラーで拒否されることを確認します。次に `dndsrc` の赤窓 `(400x300)` と `dnddst` の緑窓 `(360x280)` の 2 窓だけをタイル配置し、赤窓中心への左ボタン押下で `start_drag` を発火させて 64×64 のシアンアイコン（role 8）をカーソル下に描画、`enter` 時の MIME 受領と描画ピクセル（シアン `(0,229,255)` 系）を検証します。左ボタン解放で `drop` → `offer.finish` → `dnd_finished` まで通り `completed=1`・`drops=1` となることを確認します。

続いて `lock` クライアントを起動し、`locked` イベント後に `configure` → `ack_configure` → 全面青 `(16,64,224)`＋`(200..260)` の緑パッチ `(0,255,64)` のロックサーフェスが提示されることを待ちます。ロック画面の PPM（`/tmp/m8_2_lock_screen.ppm`）で全面青・緑パッチ・通常窓が見えなくなっていること（カーソル・通常窓の完全遮断）をピクセル確認し、ロック面へ `KEY_SPACE` を送信してロック面自身のキーボード処理で `unlock_and_destroy` が実行され、`/tmp/m8_3_after_unlock.ppm` で通常窓の赤 `(208,40,40)` が復帰することを検証します。最後に `lockcommit`（初回 `ack_configure` 前 commit）と `locknull`（NULL バッファ commit）が `commit_before_first_ack`／`null_buffer` で拒否されることを確認して `[self-test] PASS` を出します。

公開用の貢献規程（英語）を [`CONTRIBUTING.md`](./CONTRIBUTING.md) に整備しました。アーキテクチャの原則（C シムと Odin の責務分担・サーフェスロール不変・フレームコールバックの保証・セッションロックのセキュリティ不変条件）、ビルド・単体テスト・マイルストーンセルフテスト・スクリプト検証手順、プロトコル追加の 8 ステップ手順、PR チェックリストを記載しています。

### M9 の自動セルフテスト（`wp_presentation-time`・HiDPI／分数スケール・`xdg-shell` 状態と min/max ヒント）

```bash
./build/tessera --socket tessera-m9test --m9-test
```

`tests/m9_client.c` を `pres`・`scale`・`fracdup`・`badsize`・`xdgstate` の 5 モードで起動します。
- `pres`: `wp_presentation`（v2 広告、`clock_id` で `CLOCK_MONOTONIC` を通知）に対して `feedback(surface, cb)` で `wp_presentation_feedback` を登録し、1 枚目の通常バッファ提示で `sync_output`（バインド済み `wl_output` ごと）・`presented`（`sec_hi/sec_lo`・`nsec < 1e9`・`refresh_ns`・単調増加する `seq`・`WP_PRESENTATION_FEEDBACK_KIND_VSYNC`）を受け取ること、次の提示前に置き換えられた未提示フィードバックが `discarded` で破棄されること、NULL バッファ（非表示）commit に紐付いたフィードバックが即座に `discarded` になることを検証します。
- `scale` / `fracdup`: 整数 `wl_surface.set_buffer_scale(2)` で物理 `600×600`・論理 `300×300` を attach し、CPU 側の間引き縮小を廃止して**バッファ原寸のままテクスチャ化**するため、物理奇数列 `x=101` の 1 物理ピクセル赤線（旧方式の 2 ピクセル間引きでは消える位置）が描画結果 PPM（`/tmp/m9_1_hidpi_scale2.ppm`）に残ることをピクセルと PNG 目視の両方で確認します。次に `wp_fractional_scale_manager_v1` で `preferred_scale=180`（1.5x）を受け取り、`wp_viewporter` の `set_destination(400, 300)` を併用して物理 `600×450` バッファから論理 `400×300` を得ます（`/tmp/m9_2_fractional.ppm` で色を確認）。`fracdup` が同一 `wl_surface` への 2 回目の `get_fractional_scale` で `WP_FRACTIONAL_SCALE_MANAGER_V1_ERROR_FRACTIONAL_SCALE_EXISTS` を受けることも検証します。
- `xdgstate` / `badsize`: `set_min_size(400,300)`・`set_max_size(1000,900)` が double-buffered（`wl_surface.commit` で確定し WM へ通知）に反映されること、`set_maximized` で `MAXIMIZED` state と作業領域サイズ（max ヒント `1000` でクランプされた `1000×720`）の `configure`、画像のシアン `0x14d2dc` 塗り（`/tmp/m9_3_maximized.ppm`）が得られることを確認します。`set_fullscreen(NULL)` では `MAXIMIZED`／`TILED_*` を含まない `FULLSCREEN` state と出力全面 `1280×720` で `configure` され、パネル類や通常タイル窓より上に描画されて画面四隅までピンク `0xe628aa` になること（`/tmp/m9_4_fullscreen.ppm`）を検証します。`unset_fullscreen`・`set_maximized` → `unset_maximized` で通常の `TILED_*` 状態へ戻り、`badsize`（max `300×200` に対し min `400×300`）が `XDG_TOPLEVEL_ERROR_INVALID_SIZE` で拒否されることを確認して `[self-test] PASS` を出します。

### M10 の自動セルフテスト（`wp_viewporter`・`[display] scale`・最小化／最大化・インタラクティブリサイズ）

```bash
./build/tessera --socket tessera-m10test --m10-test
```

`tests/m10_client.c` を `pres`・`vp`・`frac`・`win` と 5 つのエラーモード（`vp-dup`・`vp-badval`・`vp-badsize`・`vp-oob`・`vp-nosurf`）で起動して順に検証し、すべて通ると `[self-test] PASS` を出力して終了します（検証用 PPM は `/tmp/m10_1_vp_full.ppm`・`/tmp/m10_2_vp_crop.ppm`・`/tmp/m10_3_vp_noattach.ppm`・`/tmp/m10_4_minimized.ppm`・`/tmp/m10_6_fullscreen.ppm`）。

- **`wp_presentation` リフレッシュ周期**: 出力リフレッシュを 120 Hz（`120000` mHz）に設定し、`wl_output` の mode refresh が `120000` で `presented` の `refresh_ns` が `8333333`（`1e12 / 120000` 丸め）になることを確認します。
- **`wp_viewporter` のクロップ・論理サイズ・no-attach commit**: 4 象限を赤・緑・青・黄に塗った 200×200 バッファの 4 色をピクセルで確認後、`set_source(100, 0, 100, 100)`（固定小数点換算値）＋ `set_destination(120, 80)` で論理サイズが `120x80`、テクスチャ UV が `(0.5, 0)-(1, 0.5)` になり、画面上のサンプル点がすべて右上象限の緑になることを確認します。続けて attach なしで `set_destination(160, 90)` のみ変更する commit でもクロップ内容と現在バッファが維持されることを検証します。
- **`[display] scale` ライブリロード**: 設定ファイルの `scale` を `1.0` → `1.5` → `1.25` と書き換えて `SIGHUP` を送り、`preferred_scale` が `120` → `180` → `150` と再送され、`wl_output` の scale／mode が `1`・`1280x720` から `2`・`2560x1440` へ切り替わることを確認します。
- **最小化・復帰・最大化・リサイズ**: `win` クライアントからの `xdg_toplevel.set_minimized` でタイルツリーから葉が外れてフォーカスが移り、`Alt+U` でツリーへ復帰すること、`Alt+X` で `MAXIMIZED` の `1280x720` configure が届くこと、`xdg_toplevel.resize` 要求と `Alt`＋右ドラッグの両方でインタラクティブリサイズが始まって `master_ratio` が変化し、ボタン解放で終了することを検証します。
- **プロトコルエラー 5 種**: `wp_viewporter` の `viewport_exists`（コード 0）、`wp_viewport` の `bad_value`（0）・`bad_size`（1、destination 未設定での小数 source サイズ）・`out_of_buffer`（2）・`no_surface`（3）が正しいエラーコードとインターフェース名でクライアントを切断することを確認します（サーバー標準出力の `error in client communication (pid ...)` はこの意図的な切断テストの正常ログです）。

分数スケールの設定例（`~/.config/tessera/config.toml`）:

```toml
[display]
scale = 1.5   # 1.0..4.0。wl_output.scale = ceil(scale) = 2、preferred_scale = 180 (1.5x)
```

分数スケールのクライアントでは `wp_fractional_scale_v1` と `wp_viewporter` を併用する標準的な実装方式を推奨します（`set_destination` による論理サイズ指定とバッファのクロップに対応）。`[display] scale` のライブリロードは通常の設定リロードと同じく自動（400ms の mtime 監視）または `pkill -HUP tessera` で反映されます。

### インストールとセッション起動（M7）

ビルド後に以下でシステムへインストールできます（`DESTDIR` によるパッケージング用ステージング、`PREFIX` の変更に対応）。

```bash
# デフォルト（/usr/local）へインストール
sudo ./scripts/install.sh

# パッケージ作成用に一時ディレクトリへ展開
DESTDIR=/tmp/pkg PREFIX=/usr ./scripts/install.sh
```

配置物:
- `$(PREFIX)/bin/tessera` — コンポジター本体
- `$(PREFIX)/bin/tessera-session` — TTY 起動ラッパー（`--backend tty` を付けて本体を exec、Wayland 向け環境変数を設定）
- `/usr/share/wayland-sessions/tessera.desktop` — ディスプレイマネージャー向けセッション定義（`Exec=<PREFIX>/bin/tessera-session`）

### TTY バックエンドでの実行（`--backend tty`、実機未検証）

実機の TTY コンソール（`chvt` で切り替えた VT 上）から直接起動する場合：

```bash
# 事前に診断のみ実行（modeset せず、seat / DRM コネクタ / udev input の認識状況を表示）
./build/tessera --dry-run-tty

# seatd（または logind）が動いているユーザー権限のセッションで起動
./build/tessera --backend tty
```

- 権限の取得には `libseat`（`seatd` または `logind`）を使います。`seatd` を使う場合は `sudo systemctl enable --now seatd` などで起動し、ユーザーが `seat` グループに属している必要があります。
- 終了・復帰: `Ctrl+Alt+Q`（または `Ctrl+Alt+Esc` / `Ctrl+Alt+Backspace`）・`Ctrl+C`（SIGINT）で通常終了し、保存しておいた CRTC 状態と VT を復帰します。VT 切替は `Ctrl+Alt+F1`〜`F12`、別 VT へ移動すると libseat 経由で入力と DRM master を解放し、戻ってくると再取得して再描画します。
- **現在の検証範囲**: WSL 環境でビルド・`--dry-run-tty`・接続コネクタなしでの安全なエラー終了（exit 1）まで確認しています。**実機 KMS 画面表示・物理入力・VT 切替は未検証**なので、実験は表示を失っても切り戻せる環境（SSH からの強制終了・別 VT）で行ってください。

### 外部バー・シェルの動作確認（Waybar / Quickshell）

nested 起動後、公開された `WAYLAND_DISPLAY` に向けて起動できます。両方とも `zxdg_output_manager_v1`（v3）と layer-shell・xdg-decoration 経路で動作し、バーの文字・背景が正しく表示されます（Quickshell の Qt Wayland 側のクリップボード破棄クラッシュも修正済み）。

```bash
WAYLAND_DISPLAY=tessera-0 waybar
WAYLAND_DISPLAY=tessera-0 quickshell -p /path/to/shell.qml
```

## ロードマップの要約

| 段階 | 目標 |
| --- | --- |
| M0 | `libwayland-server` で global を公開し、`wayland-info` が通る（完了） |
| M1 | nested バックエンド＋ GLES3 レンダラ＋ `xdg-shell` で `foot` が開いてタイル・入力・終了ができる（完了） |
| M2 | コンテナツリー・モード操作・バネ物理の統合・ポップアップ表示（現在ここ・完了） |
| M3a | TOML 設定とライブリロード・layer-shell・コピペ（data-device / primary-selection）（完了） |
| M3b | 日本語 IME（text-input-v3 / input-method-v2 / virtual-keyboard-v1、fcitx5＋mozc 検証済み）・サブサーフェス合成（現在ここ・完了） |
| M4 | TTY 実機バックエンド（libseat + DRM + GBM + libinput）実装・`--backend tty`（完了。実機 KMS 検証は残課題） |
| M5 | 2パスシェーダー・空間カメラ Overview・Grid・Layout_Edit の本実装（完了。効果の設定切替対応） |
| M6 | `zwp_linux_dmabuf_v1`（v3・LINEAR）と EGLImage GPU 取り込み・mmap フォールバック（完了。実機 TTY 上での検証・modifier 拡張は残課題） |
| M7 | サーバーサイドカーソル（ロール 6・hotspot・フォールバック矢印）・`xdg_activation_v1`・セッションスクリプト／`install.sh`（完了） |
| M8 | `ext_session_lock_v1` セッションロック（ロール 7・ロック面隔離・死亡時ロック維持）・`wl_data_device` ドラッグ＆ドロップ（ロール 8・action ネゴシエーション・`used` ソース拒否）・`CONTRIBUTING.md`（完了。実機 TTY ロック検証は残課題） |
| M9 | `wp_presentation-time`（v2・`CLOCK_MONOTONIC`・`presented`/`discarded`）・HiDPI 原寸テクスチャ化（整数 `buffer_scale`）と `wp_fractional_scale_v1`・`xdg-shell` の最大化／フルスクリーン状態と min/max サイズ double-buffer 制約（完了。実機リフレッシュ周期の厳密測定・複数モニターは残課題） |
| M10 | `wp_viewporter`（v1・UV クロップ・全 5 種プロトコルエラー）・TOML `[display] scale` ライブリロードと分数スケール／`wl_output` 統合・`wp_presentation` の動的 `refresh_ns`・最小化と `Alt+F`／`Alt+X`／`Alt+Z`／`Alt+U`・インタラクティブリサイズ（完了。実機 TTY での 120Hz／HiDPI 検証・複数モニター・`xdg_toplevel.move` は残課題） |

詳細は [`DESIGN.md`](./DESIGN.md) を参照してください。
