# tessera

**tessera** — *tessera*（ラテン語で「モザイクタイルの一片」）。小さな矩形が組み合わさってひとつの空間をつくる、オープンソースの Wayland タイリングコンポジターです。

- リポジトリ: <https://github.com/Keychrom/tessera>
- ライセンス: **MIT**
- 言語・描画: **Odin** ＋ **OpenGL ES 3（GLSL）**（C シム最小限併用）
- 設計の正本: [`DESIGN.md`](./DESIGN.md)

> **Status: M0（極初期の開発段階）**
> このリポジトリはまだ **Wayland サーバーの最小スパイクと WM の純粋ロジック** だけを含む未完成のソフトウェアです。**実用には使えません**。窓を画面に合成して表示するレンダラー（GLES3）と `xdg-shell` はこれから実装します。

---

## English Summary

`tessera` is an experimental Wayland tiling compositor built from scratch in **Odin** with an **OpenGL ES 3** renderer (in progress).
It does **not** use `wlroots` or `Smithay`: the protocol semantics, compositing, window management, physics, and spatial camera are written in-house, while low-level C libraries (`libwayland-server`, `libdrm`, `gbm`, `libinput`, `libseat`, `libxkbcommon`) are used as thin plumbing shims.

### Why the name?

A *tessera* is one of the small square tiles that make up a mosaic. Tiling windows, spring-animated tiles, and camera-driven spatial layouts are all arrangements of "tesserae" on screen.

### Design principles (public-ready from day one)

1. **Protect the user's session above all else.** A compositor crash on someone else's machine means losing their work. Bounds checks, client isolation, and clean VT/seat recovery come before flashy effects.
2. **Standard protocols only — no custom Wayland protocols.** External bars (`waybar`), launchers (`fuzzel`), wallpaper tools, and IMEs (`fcitx5`) should work unmodified.
3. **Nested is a first-class development target.** Contributors should be able to develop and test tessera inside their existing Wayland session without switching to a TTY.
4. **Distinctive visuals are optional.** Spring physics, shaders, spatial camera, custom tiling rules, and modal interaction are all switchable via configuration.

### Five pillars of originality

- **Spring physics** — Logical layout commits instantly; visual geometry follows with spring integration.
- **Shaders** — Two-pass offscreen FBO compositing for window transitions and spatial effects.
- **Spatial camera** — Camera position/zoom matrix decoupled from the tiling tree, with overview navigation.
- **Custom tiling rules** — Pure layout functions over a container tree (master-stack, monocle, more to come).
- **Modal operation** — A mode state machine linking keybindings, borders, and shader feedback.

---

## 日本語の説明

### tessera とは

wlroots も Smithay も使わず、Wayland プロトコルの意味論・合成レンダラ・ウィンドウ管理・空間表現を自分たちの設計で組み上げるコンポジターです。
「配管（ソケット通信やドライバ窓口）」だけを薄い C シム経由で借り、その上の「振る舞い（窓の配置・バネの動き・カメラ・シェーダー・モード操作）」はすべて自前で書きます。

名前の **tessera（テッセラ）** は、モザイク画を構成する1枚1枚のタイルのこと。タイル状に並ぶ窓も、バネで弾む動きも、空間カメラで引いて眺める俯瞰も、すべて「小さな矩形の組み合わせ」として捉えるコンセプトです。

### 現在動く範囲（M0 のスパイク）

現在のコードで実装しているのは以下の最小範囲です。

- `libwayland-server` を使った Wayland サーバーの起動・ソケット公開・内蔵 `wl_shm` の初期化
- `wl_compositor`（バージョン4）と `wl_output`（1280×720, 60Hz として報告）の global 公開
- `wl_region` と最小限の `wl_surface` の受け付け（バッファ内容の合成は未実装。`release` と `frame` コールバックのみ返してクライアントが停止しないようにする）
- マスター/スタック・モノクルの配置計算と、バネ物理（スプリング）の純粋 Odin モジュールと単体テスト

### ライセンスと参考実装のルール

- 本プロジェクトのコードは **MIT** で公開します。
- GPL-3.0 のコンポジター（`LieraOS/odin-compositor`、niri など）の**コードの複製・翻訳・移植は行いません**。公開されている設計思想や失敗の知見のみを参考にし、仕様の正典は [wayland.app](https://wayland.app/protocols/) を使います。
- プロトコル XML を同梱した場合は `THIRD_PARTY_NOTICES` に著作権表示を記載します。

---

## 対象環境と依存パッケージ（Arch Linux / AMD Radeon）

開発の主戦場は Linux の Mesa 系 GPU（AMD Radeon / Intel）です。NVIDIA・マルチ GPU・HDR は初期スコープ外です。

Arch Linux での依存導入例（M0 のビルドに必要なのは `wayland`（`wayland-server.h` / `libwayland-server`）とコンパイラ群だけです）:

```bash
sudo pacman -S --needed base-devel clang pkgconf wayland wayland-protocols \
  libdrm mesa libinput libxkbcommon libseat systemd-libs

# 動作確認用クライアント
sudo pacman -S --needed foot weston
```

Odin コンパイラが必要です。公式配布（<https://odin-lang.org/>）または Arch の信頼できるパッケージ（`odin-bin` 等）をインストールしてください（同名の別ソフトウェアに注意）。

## ビルドと実行（M0）

```bash
./build.sh

# ビルドされたサーバーを起動（自動で wayland-N ソケットを作る）
./build/tessera

# 特定のソケット名を指定して起動
./build/tessera --socket tessera-0
```

起動すると標準出力に `WAYLAND_DISPLAY=...` が表示されます。**別のターミナルから**次のコマンドで global と出力情報が読めるかを確認できます。

```bash
WAYLAND_DISPLAY=<表示されたソケット名> weston-info
```

`wl_compositor`、`wl_shm`、`wl_output` が列挙され、1280×720 のモードが表示されれば M0 の通信経路は動いています。Ctrl+C で終了します（実際の窓の表示は M1 の `xdg-shell` とレンダラ実装後になります）。

### 単体テスト

WM の配置関数とスプリング物理はシステムライブラリに依存しない純粋な Odin コードなので、それぞれ個別にテストできます。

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
| M0 | `libwayland-server` で global を公開し、`weston-info` が通る（現在ここ） |
| M1 | nested バックエンド＋ GLES3 レンダラ＋ `xdg-shell` で `foot` が1枚開く |
| M2 | コンテナツリー・モード操作・バネ物理の統合 |
| M3 | layer-shell・コピペ・日本語 IME（fcitx5）・TOML 設定 |
| M4 | TTY 実機バックエンド（libseat + DRM + GBM）・dmabuf・公開用整備 |
| M5 | 2パスシェーダー・空間カメラ・複数タイルルールの本実装 |

詳細は [`DESIGN.md`](./DESIGN.md) を参照してください。
