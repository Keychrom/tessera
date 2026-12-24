# tessera

**tessera** — *tessera*（ラテン語で「モザイクタイルの一片」）。小さな矩形が組み合わさってひとつの空間をつくる、オープンソースの Wayland タイリングコンポジターです。

- リポジトリ: <https://github.com/Keychrom/tessera>
- ライセンス: **MIT**
- 言語・描画: **Odin** ＋ **OpenGL ES 3（GLSL ES 3.00）**（C シム最小限併用）
- 設計の正本: [`DESIGN.md`](./DESIGN.md)

> **Status: M2（タイリングとバネ）完了・まだ開発初期**
> 既存の Wayland セッション内に `tessera` の窓を開き、その中で複数の `foot` がマスター／スタック・BSP・モノクルのツリー配置で並び、スプリングによる位置・サイズ補間とモード操作（移動／リサイズ）・ポップアップ表示が動く段階です。**日常の実用環境で使える状態ではありません**（TTY/DRM 実機バックエンド、dmabuf、layer-shell、クリップボード、IME 等は未実装）。

---

## English Summary

`tessera` is an experimental Wayland tiling compositor built from scratch in **Odin** with an **OpenGL ES 3** renderer.
It does **not** use `wlroots` or `Smithay`: protocol semantics, SHM surface management, compositing, window management, and keybinding policy are written in-house, while low-level C libraries (`libwayland-server`, `libwayland-client`, `libwayland-egl`, `EGL`/`GLESv2`, `libxkbcommon`) are used as thin plumbing shims.

### Milestone M2 (Tiling & Springs, on top of M1)

- Runs inside an existing Wayland session (`XDG_RUNTIME_DIR` / `WAYLAND_DISPLAY`) as a regular `xdg_toplevel` window backed by `wl_egl_window` + EGL/GLES3.
- Exposes its own Wayland socket with `wl_compositor` (v4), `wl_output` (v3), `wl_seat` (v7, keyboard + pointer), `wl_shm` (internal `libwayland-server`), `xdg_wm_base` (v5, with ping/pong liveness check), `zxdg_decoration_manager_v1` (client-side decoration), and minimal `wl_subcompositor` / `wl_data_device_manager` stubs for client compatibility.
- **Container tree (`src/wm/tree.odin`)**: pure Odin binary tree with `Split_Dir` (`Horizontal` / `Vertical`) and `ratio` per branch, removal collapsing, directional focus (`focus_in_direction`), tree move/swap (`tree_move_focused` / `tree_swap_leaves`) and subtree ratio resizing (`tree_resize_focused`).
- **Layouts**: `Master_Stack` (default, `master_ratio` adjustable), `Monocle` (`Alt+M`), and pure-tree **BSP** (`Alt+B` inserts tree splits along horizontal/vertical branches).
- **Modal operation**: `Normal` mode (cyan focus border) and `Move_Resize` mode (amber border, 3px) managed by a pure state machine (`resolve_mode_binding`). Plain `hjkl`/arrows swap/move the focused window; `Shift+hjkl` resizes splits.
- **Springs**: logical geometry commits immediately, while rendered rectangles are interpolated by 4 independent springs per window (`spring_x/y/w/h`). Position springs use `stiffness=300, damping=32` (brisk, near-critically damped) and size springs use `stiffness=170, damping=28` (gentler to reduce text distortion).
- **Popups**: `xdg_popup` surfaces (with `xdg_positioner` anchor/gravity/offset and `reposition`) are composited above tiling toplevels. Clicking outside a popup sends `xdg_popup.popup_done` to dismiss it.
- **Pointer routing**: hit-tests windows in screen space (popups first, then toplevels) and forwards surface-local coordinates, button events, and scroll (`axis` converted back from `value120` to `wl_fixed_t`).

### Keybindings (inside the nested tessera window)

| Mode | Binding | Action |
| --- | --- | --- |
| Normal | `Alt+Enter` | Spawn `foot` |
| Normal | `Alt+Q` | Send close request to focused window |
| Normal | `Alt+J` / `Alt+K` | Cycle focus to next / previous mapped window |
| Normal | `Alt+Left/Right/Up/Down` | Directional focus (geometry-based) |
| Normal | `Alt+M` | Toggle `Monocle` (returns to `Master_Stack`) |
| Normal | `Alt+B` | Toggle `BSP` (returns to `Master_Stack`) |
| Normal | `Alt+R` | Enter `Move_Resize` mode (amber border) |
| Move/Resize | `H` / `J` / `K` / `L` or arrows (no Shift) | Move/swap focused window in that direction |
| Move/Resize | `Shift+H` / `Shift+L` (or arrows) | Shrink / grow horizontal split (`master_ratio` in Master_Stack) |
| Move/Resize | `Shift+K` / `Shift+J` (or arrows) | Grow / shrink vertical split |
| Move/Resize | `Esc` / `Enter` / `Alt+R` | Exit `Move_Resize` mode (back to cyan border) |

### Automated self-test

```bash
./build/tessera --socket tessera-selftest --self-test --spawn-foot
```

The self-test starts 3 `foot` instances and verifies container-tree leaves and Master_Stack mapping, keyboard delivery, spring interpolation toward Monocle targets, `Alt+B` BSP switching, `Move_Resize` entry (`Alt+R`), resize/move actions and `Esc` exit, popup mapping + outside-click dismissal via `tests/popup_client.c` (`popup_done`, exit code 0), `Alt+Q` closing one window (leaving 2 toplevels and 2 tree leaves), and clean shutdown (socket removed, no leftover processes, exit code 0).

### Known limitations (M2)

- **SHM buffers only**: `wl_drm` / `zwp_linux_dmabuf_v1` are intentionally **not advertised**. SHM pixels are copied into CPU memory on commit and uploaded via `glTexImage2D`. Size interpolation scales the last committed texture until the client's new size commits (font-cell rounding means buffer size can be slightly smaller than tile target).
- **Subsurfaces**: subsurface buffers are released immediately and not yet composited. Popups use `on_popup_created` relative coordinates and `reposition`; grab-based stacking across nested multi-level popups is minimal.
- **Clipboard / primary selection / layer-shell / IME / server-side cursors / TOML config / XWayland / TTY-DRM backend** are future milestones (M3–M4).

---

## 日本語の説明

### tessera とは

wlroots も Smithay も使わず、Wayland プロトコルの意味論・合成レンダラ・ウィンドウ管理・空間表現を自分たちの設計で組み上げるコンポジターです。
「配管（ソケット通信やドライバ窓口）」だけを薄い C シム経由で借り、その上の「振る舞い（窓の配置・バネの動き・カメラ・シェーダー・モード操作）」はすべて自前で書きます。

### 現在動く範囲（M2）

- **コンテナツリーと 3 種のタイル配置**: `src/wm/tree.odin` に純粋な Odin の二分木コンテナを実装。窓の挿入（フォーカス中の葉を分割）、削除（親ブランチを畳んで兄弟を昇格）、方向フォーカス、木内の入れ替え・リサイズができます。レイアウトはマスター／スタック（初期値 `master_ratio=0.58`）、モノクル（`Alt+M`）、BSP（`Alt+B`）を切り替えられます。
- **モード状態機械（通常＋移動／リサイズ）**: 通常モードは水色の枠線、`Move_Resize` モードは琥珀色（3px）の枠線で「今どのモードか」を視覚的に示します。`Move_Resize` モード中はコンポジターがキーを捕捉するため、誤ってアプリ側へショートカットが流れません。
- **バネ物理による見た目の補間**: 論理配置は即座に確定し、描画位置・サイズだけをスプリング（`stiffness`／`damping`）で補間します。位置は強め（`300, 32`）にして素早く追従させ、サイズは控えめ（`170, 28`）にして文字の歪みを抑えます。
- **ポップアップ表示と外側クリック解除**: `xdg_positioner` の anchor / gravity / offset に従って計算した座標へ `xdg_popup` を最前面に重ねて描画します。`reposition` にも対応し、ポップアップ外の左クリックで `popup_done` を送って閉じます。
- **ポインタのルーティング**: 画面上の見た目の矩形（スプリング中の位置を含む）でヒットテストを行い、ポップアップを優先しつつサーフェスローカル座標に変換して `enter` / `motion` / `button` / `axis` を送ります。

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
| M1 | nested バックエンド＋ GLES3 レンダラ＋ `xdg-shell` で `foot` が開いてタイル・入力・終了ができる（完了） |
| M2 | コンテナツリー・モード操作・バネ物理の統合・ポップアップ表示（現在ここ・完了） |
| M3 | layer-shell・コピペ（data-device / primary-selection）・日本語 IME（fcitx5）・TOML 設定 |
| M4 | TTY 実機バックエンド（libseat + DRM + GBM）・dmabuf・公開用整備 |
| M5 | 2パスシェーダー・空間カメラ・複数タイルルールの本実装 |

詳細は [`DESIGN.md`](./DESIGN.md) を参照してください。
