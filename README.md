# tessera

**tessera** — *tessera*（ラテン語で「モザイクタイルの一片」）。小さな矩形が組み合わさってひとつの空間をつくる、オープンソースの Wayland タイリングコンポジターです。

- リポジトリ: <https://github.com/Keychrom/tessera>
- ライセンス: **MIT**
- 言語・描画: **Odin** ＋ **OpenGL ES 3（GLSL ES 3.00）**（C シム最小限併用）
- 設計の正本: [`DESIGN.md`](./DESIGN.md)

> **Status: M1（nested 最小1枚〜複数トップレベルのタイリング）完了・まだ開発初期**
> 既存の Wayland セッション内に `tessera` の窓を1枚開き、その中で `foot` などの `xdg-shell` クライアントをタイル配置・描画し、キー入力・フォーカス移動・レイアウト切替・終了が動く段階です。**日常の実用環境で使える状態ではありません**（TTY/DRM 実機バックエンド、dmabuf、レイヤーシェル、IME 等は未実装）。

---

## English Summary

`tessera` is an experimental Wayland tiling compositor built from scratch in **Odin** with an **OpenGL ES 3** renderer.
It does **not** use `wlroots` or `Smithay`: protocol semantics, SHM surface management, compositing, window management, and keybinding policy are written in-house, while low-level C libraries (`libwayland-server`, `libwayland-client`, `libwayland-egl`, `EGL`/`GLESv2`, `libxkbcommon`) are used as thin plumbing shims.

### Milestone M1 (nested compositor)

- Runs inside an existing Wayland session (`XDG_RUNTIME_DIR` / `WAYLAND_DISPLAY`) as a regular `xdg_toplevel` window backed by `wl_egl_window` + EGL/GLES3.
- Exposes its own Wayland socket with `wl_compositor` (v4), `wl_output` (v3), `wl_seat` (v7, keyboard + pointer), `wl_shm` (internal `libwayland-server`), `xdg_wm_base` (v5, with ping/pong liveness check), `zxdg_decoration_manager_v1` (client-side decoration requested), and minimal `wl_subcompositor` / `wl_data_device_manager` stubs for client compatibility.
- Implements `xdg_toplevel` configure → `ack_configure` → buffer commit → map state transitions, tiled (`TILED_*` + `ACTIVATED`, no `MAXIMIZED`) sizing, SHM buffer copying (`wl_shm_buffer_begin_access` + immediate `wl_buffer.release`), per-surface OpenGL textures, and cyan focus borders.
- Pure Odin modules for layout (`Master_Stack` / `Monocle`) and spring physics with unit tests (`odin test`).

### Keybindings (inside the nested tessera window)

| Binding | Action |
| --- | --- |
| `Alt+Enter` | Spawn `foot` |
| `Alt+Q` | Send close request to focused window |
| `Alt+J` / `Alt+K` | Cycle keyboard focus to next / previous mapped window |
| `Alt+M` | Toggle layout between `Master_Stack` and `Monocle` |

### Automated self-test

`./build/tessera --socket tessera-selftest --self-test --spawn-foot` starts one `foot` automatically, spawns a second one, verifies two mapped tiled windows, sends a test key, cycles focus, toggles monocle and back, closes the focused window, verifies exactly one remaining mapped window, prints `[self-test] PASS`, and exits cleanly.

### Known limitations (M1)

- **SHM buffers only**: `wl_drm` / `zwp_linux_dmabuf_v1` are intentionally **not advertised** (GPU clients fall back to SHM). SHM pixels are copied into CPU memory on commit and uploaded via `glTexImage2D` (1-pass blit + border; no 2-pass FBO shaders yet).
- **Popups / subsurfaces**: `xdg_popup` is minimal and popups/subsurfaces are not yet composited on screen (subsurface buffers are released immediately). Minimal `wl_data_device_manager` is a clipboard-less stub, so primary selection / clipboard paste is unavailable.
- **Server-side cursors, layer-shell, IME, TOML config, XWayland, TTY/DRM backend** are future milestones (M2–M4).

---

## 日本語の説明

### tessera とは

wlroots も Smithay も使わず、Wayland プロトコルの意味論・合成レンダラ・ウィンドウ管理・空間表現を自分たちの設計で組み上げるコンポジターです。
「配管（ソケット通信やドライバ窓口）」だけを薄い C シム経由で借り、その上の「振る舞い（窓の配置・バネの動き・カメラ・シェーダー・モード操作）」はすべて自前で書きます。

名前の **tessera（テッセラ）** は、モザイク画を構成する1枚1枚のタイルのこと。タイル状に並ぶ窓も、バネで弾む動きも、空間カメラで引いて眺める俯瞰も、すべて「小さな矩形の組み合わせ」として捉えるコンセプトです。

### 現在動く範囲（M1）

- **nested バックエンド**: 親 Wayland サーバーに `xdg_toplevel` の窓として接続し、`wl_egl_window` 上に EGL / GLES3 コンテキストを構築して描画します。
- **独自 Wayland ソケット公開**: `wl_compositor` v4、`wl_shm`（内蔵）、`wl_output` v3、`wl_seat` v7（キーボード・ポインタ、xkb キーマップ配布）、`xdg_wm_base` v5（ping/pong の応答監視つき）、`zxdg_decoration_manager_v1`（`client-side` を指定）を公開します。
- **`foot` の起動と配置**: `xdg_toplevel` の初期 configure → `ack_configure` → バッファ commit の状態機械を経てマッピングします。`MAXIMIZED` を付けず `TILED_*`＋`ACTIVATED` の状態を送り、タイル矩形へ収まるサイズを指定します。
- **SHM の取り込みと合成**: `wl_shm_buffer_begin_access` でロックしてピクセルをサーバー側バッファへコピーし、即座に `wl_buffer_send_release` を返します。サーフェスごとの GL テクスチャに載せ、非フォーカス窓→フォーカス窓の順に描画してフォーカス窓に水色の枠線を付けます。
- **キー・マウス入力とフォーカス**: 親窓から受け取ったキー・ポインタイベントをフォーカス中のクライアントへ転送します。コンポジターのキーバインド（`Alt` 修飾）はフォーカス移動・レイアウト切替・起動・終了に使います。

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
  libdrm mesa libxkbcommon

# 動作確認用クライアント
sudo pacman -S --needed foot wayland-utils
```

Odin コンパイラが必要です。公式配布（<https://odin-lang.org/>）または Arch の信頼できるパッケージ（`odin-bin` 等）をインストールしてください（同名の別ソフトウェアに注意）。

## ビルドと実行（M1 nested）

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

`wayland-info` で `wl_compositor`、`wl_shm`、`wl_seat`、`xdg_wm_base`、`zxdg_decoration_manager_v1` が列挙され、`foot` を追加で起動するとタイルが分割されて複数窓が並びます。ネスト窓を閉じるか `Ctrl+C`（SIGINT）で `tessera` が終了し、ソケットファイルも削除されます。

### 自動セルフテスト（M1 検証）

手動操作なしで `foot` 2枚のマッピング・タイル配置・キー送信・フォーカス循環・Monocle 切替・`Alt+Q` による閉窓・終了処理を一通り検証できます。

```bash
./build/tessera --socket tessera-selftest --self-test --spawn-foot
# 末尾に [self-test] PASS と表示され、正常終了（exit code 0）します
```

### WSLg で動かす場合の注意

Windows の WSL2（WSLg）上でもローカルビルド＋実行確認ができます。

- `XDG_RUNTIME_DIR=/mnt/wslg/runtime-dir WAYLAND_DISPLAY=wayland-0` を指定して起動します。
- 環境によって Mesa EGL がソフトウェアレンダリング（llvmpipe）にフォールバックするため、次の環境変数を指定すると確実です（実行速度は CPU 依存です）。
  - `LIBGL_ALWAYS_SOFTWARE=1`
  - `LIBGL_DRIVERS_PATH=/usr/lib/x86_64-linux-gnu/dri`

### 単体テスト

WM の配置関数・ウィンドウ状態遷移・キーバインド判定とスプリング物理はシステムライブラリに依存しない純粋な Odin コードなので、それぞれ個別にテストできます。

```bash
mkdir -p build
odin test src/wm -out:build/test-wm
odin test src/anim -out:build/test-anim
```

## 設定ファイル（設計予定・M3 で実装）

- 形式: **TOML**
- 読み込み順: `$XDG_CONFIG_HOME/tessera/config.toml` → `~/.config/tessera/config.toml` → `/etc/xdg/tessera/config.toml` → 内蔵デフォルト
- ライブリロード（設定ミス時は実行中の設定を維持してエラーを通知）
- サンプル: [`examples/config.toml`](./examples/config.toml)

## ロードマップの要約

| 段階 | 目標 |
| --- | --- |
| M0 | `libwayland-server` で global を公開し、`wayland-info` が通る（完了） |
| M1 | nested バックエンド＋ GLES3 レンダラ＋ `xdg-shell` で `foot` が開いてタイル・入力・終了ができる（現在ここ・完了） |
| M2 | コンテナツリー・モード操作・バネ物理の統合・ポップアップ表示 |
| M3 | layer-shell・コピペ（data-device / primary-selection）・日本語 IME（fcitx5）・TOML 設定 |
| M4 | TTY 実機バックエンド（libseat + DRM + GBM）・dmabuf・公開用整備 |
| M5 | 2パスシェーダー・空間カメラ・複数タイルルールの本実装 |

詳細は [`DESIGN.md`](./DESIGN.md) を参照してください。
