# Waylandコンポジター 設計仕様書（開発版 v0.14）

> **現在の版（v0.14）**: M10 として `wp_viewporter` v1（`set_source`／`set_destination` の UV クロップ＆スケーリング描画、double-buffer、`viewport_exists`・`bad_value`・`bad_size`・`out_of_buffer`・`no_surface` の各プロトコルエラー）、TOML `[display] scale`（1.0〜4.0）とライブリロードによる `wl_output.scale`・`preferred_frac_120`・モード解像度の一括更新、`wp_presentation` の動的 `refresh_ns`（`refresh_mhz` から算出、DRM モード連動）、最小化（`xdg_toplevel.set_minimized` と `Alt+Z`／`Alt+U`）、WM ショートカットからの最大化（`Alt+X`）／フルスクリーン（`Alt+F`）、インタラクティブリサイズ（`xdg_toplevel.resize` 要求と `Alt`＋右ドラッグ）を実装した。`--m10-test` と既存全回帰（M1〜M9 相当の 9 本＋M10）の PASS、スクリーンショット目視確認を済ませた。詳細は §19 に記載。

> **進捗メモ（v0.13）**: M9 として `wp_presentation`（`presentation-time` v2、`clock_id=CLOCK_MONOTONIC`、`feedback` の `sync_output`／`presented`／`discarded` ライフサイクル）、HiDPI 対応（整数 `buffer_scale` のバッファを原寸テクスチャ化して描画矩形で論理サイズへ縮小する GPU 経路、および `wp_fractional_scale_v1` の `preferred_scale` に基づく 120 分率論理サイズ算出）、`xdg-shell` の最大化／フルスクリーン状態（排他的な state 遷移、`MAXIMIZED`／`FULLSCREEN` configure states と `TILED_*` の切替、層別の描画順とポインタ振り分け）と `set_min_size`／`set_max_size` の double-buffer 検証・WM クランプを実装した。`--m9-test` によるプロトコル・ピクセル・スクリーンショット検証と既存全回帰の PASS を確認済み。詳細は §18 に記載。

> **進捗メモ（v0.11）**: M7 としてサーバーサイドカーソル（`wl_pointer.set_cursor` の role 検証・cursor ロール 6・hotspot 反映・NULL 時の内蔵フォールバック矢印描画）と `xdg_activation_v1` v1（使い捨てランダムトークンによるフォーカス昇格）を実装した。あわせて TTY 起動ラッパー `assets/tessera-session` とインストーラ `scripts/install.sh`（`/usr/share/wayland-sessions/tessera.desktop` 配置）を整備し、`--m7-test` でカーソル画像・role 変更プロトコルエラー・トークン使い回し拒否を自動検証した。詳細は §16 に記載。

> **進捗メモ（v0.10）**: M6 として `zwp_linux_dmabuf_v1`（v3 広告）を実装し、GPU dmabuf バッファを `eglCreateImageKHR`（`EGL_LINUX_DMA_BUF_EXT`）→ `glEGLImageTargetTexture2DOES` で GLES テクスチャへゼロコピー取り込みできるようにした。初期範囲は `DRM_FORMAT_ARGB8888` / `DRM_FORMAT_XRGB8888`・単一プレーン・`DRM_FORMAT_MOD_LINEAR` に絞り、EGLImage 化できない環境向けに `mmap` コピーのフォールバックも備える。`y_invert` フラグによる UV 反転、非広告 modifier の非致命 `failed`、不正フォーマットのプロトコルエラー拒否を `--m6-test` で検証した。詳細は §15 に記載。

> **進捗メモ（v0.9）**: M5 の独自性本実装を完了した。窓ごとに一度オフスクリーン FBO へ描いてからフラグメントシェーダー（SDF 角丸・任意の9タップブラー・フェード／スケール）で合成する **2 パス描画**（`[effects]` で無効化可能）、ワールド↔画面の逆変換を通す **空間カメラと `Alt+V` の Overview（俯瞰）モード**、ブランチ分割比率を直接編集する **`Alt+L` の Layout_Edit モード**、`Alt+G` の **Grid タイル配置**を実装。4 モード（Normal／Move_Resize／Overview／Layout_Edit）の枠線色分けを統一した。詳細と検証結果は §14 に記載。
>
> **進捗メモ（v0.8）**: M4 の TTY 実機バックエンド（`libseat` + `libdrm` atomic/KMS + `gbm` + `EGL_PLATFORM_GBM_KHR` + `libinput` + `xkbcommon`）を `--backend tty`（または `--tty`）として実装した（`c_shim/tty_shim.c`）。あわせて `zxdg_output_manager_v1`（v3）と、compositor の 1 フレーム提示後に `wl_callback.done` を返す方式へのフレームコールバック延期を実装し、Waybar と Quickshell の両方が nested で正しく描画されることを画像で確認した。M4 の詳細と検証範囲・制約は §13 に記載する。

> **進捗メモ（v0.6）**: M0（最小 global 公開）・M1（nested バックエンド＋GLES3 SHM 合成＋`xdg-shell`）・M2（コンテナツリー・モード状態機械・バネ物理・`xdg_popup`）に続き、**M3a（TOML 設定ファイルとライブリロード・`wlr-layer-shell` による背景／パネル配置・`wl_data_device` および `zwp_primary_selection` によるコピペ）**を完了した。M1 の記録は §9、M2 は §10、M3a の設計判断と検証結果は §11 に記載する。IME（text-input-v3 / input-method-v2）とサブサーフェス合成は M3b へ送る。

wlroots / Smithay を使わず、プロトコルの意味論・合成描画・ウィンドウ管理・独自の空間表現を自前で実装するタイリングコンポジターの設計書。
本書は Git 管理用の正本（Markdown）であり、レビューは diff で差分を読めるよう短い文・段落で書く。

- 対象環境: Linux / Mesa 系 GPU（第一対象は AMD Radeon と Intel）、tty および nested（既存 Wayland セッション内）での起動
- 言語: Odin（C シム最小限併用）`[仮定]`
- 描画 API: OpenGL ES 3（GLSL ES 3.00）`[仮定]`
- WM 方式: タイリング主体 ＋ バネ物理・シェーダー・空間カメラ・モード操作
- 自前化のライン: `libwayland-server`・`libdrm`・`gbm`・`EGL`・`libinput`・`libxkbcommon`・`libseat` を薄い C シムとして借用
- ライセンス: MIT（第三者著作物の表示を `THIRD_PARTY_NOTICES` で維持）
- 状態表記: `[確定]` は確定要件、`[仮定]` は推奨案を仮採用した事項

---

## 1. 設計思想と要件

### 1.1 設計思想（公開・一般利用を前提にする）

この WM は GitHub で公開し、作者以外の誰でもインストールして日常使いできるソフトウェアを目指す。
そのための優先順位は次の通りとし、**下位の独自性のために上位の安定性や互換性を犠牲にしない**。

1. **利用者の作業を守る（安全性・復旧性）**
   - 他人の作業環境で動く以上、コンポジターのクラッシュやハングは作業の喪失を意味する。派手なエフェクトより「落ちにくい・壊れても即座に画面へ戻れる」を最優先にする。
   - 悪意ある・不具合のあるクライアントからの要求（巨大すぎるバッファ、不正な領域指定、応答なしの ping）を境界で拒否し、1つのクライアントの異常で本体が道連れにならないようにする。
2. **既存の Wayland エコシステムに乗る（互換性・非独自プロトコル）**
   - 外部バー・ランチャー・IME・クリップボードツールを動かすため、標準（core / stable / staging）および広く使われる `wlr-protocols` に準拠する。**独自の Wayland プロトコルは作らない**。
   - 独自性はすべて「配置・物理・カメラ・描画・操作モード」というコンポジター内部の設計とキーバインドで表現する。
3. **誰でも開発・検証できる場を第一級にする（nested と自動テスト）**
   - 他人に実機の TTY やサブ機を要求しない。開発・デバッグ・CI の基本環境を **nested バックエンド**（既存の Wayland セッション内に1ウィンドウ開く）に置く。
   - tty バックエンド（実機 DRM/KMS）はその上位の薄い実装として保ち、OS 固有・ドライバ固有の差異を隔離する。
4. **配布物として完結する（標準的な配置・設定・手順）**
   - 設定ファイル、セッションファイル（`.desktop`）、ドキュメント、ライセンス表示を揃え、ディスプレイマネージャーから選べて自分の環境に戻れる状態を作る。

### 1.2 確定要件と仮定

| 項目 | 方針 | 状態 |
| --- | --- | --- |
| 自前化・依存 | コンポジターを本体から作る。wlroots も Smithay も使わない | `[確定]` |
| 公開範囲 | GitHub で公開し、誰でも使える WM を目指す | `[確定]` |
| WM の性格 | タイリング主体。バネ物理・シェーダー・空間表現・自作タイル・モード操作の5つを実装する | `[確定]` |
| 主要ターゲット | Linux の Mesa 系 GPU（最初は AMD Radeon を実機で検証し、Intel も Mesa 経路で対象とする） | `[確定]` / 範囲拡大 |
| 非初期対象 | NVIDIA（プロプライエタリドライバの dmabuf/EGL 差異は初期スコープ外）、マルチ GPU、HDR | `[確定]`（初期は除外し README に明記） |
| 言語・描画 API | Odin ＋ OpenGL ES 3（GLSL ES 3.00） | `[仮定]` |
| ライセンス | MIT（第三者コード・XML の表示は保持。GPL-3.0 実装のコード・翻訳の流用はしない） | `[確定]` |
| 仮称 | プロジェクト名・バイナリ名は暫定的に `tessera` とする（公開時に確定する） | 暫定 |

### 1.3 借りるものと自前で書くもの

開発コストは独自の見た目より、周辺のシステム統合とプロトコル互換に吸われがちである。
「OS・カーネル・IPC の配管は借りるが、上位の振る舞いは任せない」という線引きを守る。

| 土台（借りるライブラリ） | 借りる範囲 | 自前で書く範囲 |
| --- | --- | --- |
| `libwayland-server` ＋ XML（`wayland-protocols` / `wlr-protocols`） | ソケット管理、`wl_client` / `wl_resource` の ID・バージョン管理、リクエストのデコードとコールバック、イベント送信、fd 受け渡し、内蔵 `wl_shm`（`wl_display_init_shm`） | global の公開、`wl_surface` の状態機械、xdg-shell、seat、clipboard、layer-shell、IME のリクエスト処理、フォーカス・配置・スタッキング全般 |
| `libdrm`・`gbm`・`EGL`・`GLESv2` | atomic modesetting、スワップバッファ、GL コンテキスト、dmabuf のインポート | レンダラ（2 パス合成・シェーダー・カメラ）、テクスチャの寿命管理、バッファ release のタイミング |
| `libinput`・`libxkbcommon`・`libseat` | 入力デバイスの列挙とイベント、キーマップ状態機械、TTY セッションと DRM/input ノードの権限取得 | フォーカスルーティング、キーバインド、モード操作、ポインタグラブ |

ビルド時のライブラリ・ヘッダー探索は `pkg-config`（`libdrm`, `gbm`, `egl`, `glesv2`, `libinput`, `xkbcommon`, `libseat` 等）を使い、ディストロごとのインクルードパスや `.so` の場所をソースへハードコードしない。

### 1.4 ライセンスと第三者素材の扱い

- 自身のコードは MIT。将来の選択肢として MIT / Apache-2.0 デュアルも残せるが、初版はシンプルに MIT にする。
- `protocols/` に同梱・コピーするプロトコル XML は MIT 等の著作権表示を伴うため、元のヘッダーを消さず、`THIRD_PARTY_NOTICES` にも一覧を記載する（`wayland-protocols`, `wlr-protocols`）。
- GPL-3.0 のプロジェクト（例: `LieraOS/odin-compositor`、niri）のコードは複製・移植・翻訳しない。公開ドキュメント上の設計思想と障害の類型のみ参考にし、コード解釈の確認は MIT の Weston / TinyWL 等で行う。
- 外部クライアント（`foot`, `waybar` 等）を実行してテストするだけでは配布物のライセンスに影響しない。テスト用のスクリプトやドキュメントで名前を出す場合も事実にとどめる。

---

## 2. 全体構成とメインループ・物理

### 2.1 層構成

WM コアと物理・配置は GL やシステムライブラリに依存しない純粋な Odin のロジックとして切り離す。
これが nested と tty の切り替え、将来の言語・描画 API 変更、単体テストのしやすさを担保する。

```text
+-----------------------------------------------------------------------+
| 1. WM コア層（純粋 Odin）                                              |
|    コンテナツリー・配置ポリシー・フォーカス・モード状態機械・設定モデル    |
+-----------------------------------------------------------------------+
| 2. 空間・物理層（純粋 Odin）                                           |
|    カメラ（中心・ズーム・行列変換）・スプリング群・ヒットテスト           |
+-----------------------------------------------------------------------+
| 3. シーン＆レンダラ層                                                  |
|    描画ノード順・GLES3・2 パスシェーダー・テクスチャと wl_buffer の寿命   |
+-----------------------------------------------------------------------+
| 4. バックエンド層（共通インターフェースで切り替え）                      |
|    nested（libwayland-client + xdg-shell、開発・CI の主戦場）           |
|    tty（libseat + libdrm atomic + GBM + libinput、実機実行用）           |
+-----------------------------------------------------------------------+
| 土台 C シム（pkg-config で検出）                                        |
| libwayland-server / libdrm / gbm / EGL / libinput / xkbcommon / libseat |
+-----------------------------------------------------------------------+
```

### 2.2 メインループと時計

- **単一スレッド・イベント駆動**: `wl_display_get_event_loop` の epoll 系イベントループを基軸に、Wayland ソケット、DRM の page-flip 完了、libinput、スプリング用タイマーを集約する。
- **シグナルは直接処理しない**: `SIGTERM` / `SIGINT` / `SIGHUP`（設定リロード用）は self-pipe でイベントループに流し、ハンドラ内で GL やライブラリの解放処理を呼ばない。`SIGUSR1` 等の使い道は後で割り当てる。
- **論理配置は即決、描画だけ補間**: タイルツリーの論理矩形（logical rect）は入力の瞬間に確定する。スプリングは見た目の矩形（visual rect）だけを動かす。これによりアニメーション中の追加の配置操作でも状態が破綻しない。
- **アニメーションの時計**: `wl_surface.frame` はクライアントへの「次の描画の合図」であってアニメーションのクロックにしない。時計は `clock_gettime(CLOCK_MONOTONIC)` の経過時間から取る。
- **ヒットテスト**: ポインタやクリック判定は「現在の見た目の矩形＋カメラ逆行列」を使う。見た目と操作位置のズレを防ぐため、座標変換は一箇所の行列に集約する。

### 2.3 バネモデル

パラメータは剛性 `stiffness`（k）と減衰 `damping`（c）を持ち、減衰比 ζ = c / (2√k) が 0.7〜0.9 になるよう揃えて、位置・サイズ・カメラがバラバラに跳ねないようにする。数値感覚の参考に niri の公開 Wiki の考え方（減衰比・剛性）は使うが、コードは写さない。

```odin
// Odin — 半陰的オイラー法で 1 ステップ進める
Spring :: struct {
    x, v:               f32, // 現在値・速度（位置・幅・高さごとに独立）
    target:             f32, // 論理レイアウトが決めた目標値
    stiffness, damping: f32, // k, c
}

spring_step :: proc(s: ^Spring, dt: f32) {
    force := s.stiffness * (s.target - s.x) - s.damping * s.v
    s.v += force * dt
    s.x += s.v * dt
}
// フレーム間の経過時間は 1/240 秒以下の固定刻みに分割して回し、
// フレーム落ちの際の発散を防ぐ。
```

---

## 3. 状態管理・バッファ・設定の鉄則

### 3.1 サーフェスとバッファのルール

自前コンポジターの障害の大半は WM のセンスではなく、状態遷移とバッファ寿命の扱いで起きる。以下を不変条件として設計に組み込む。

| テーマ | 守るルール |
| --- | --- |
| ロール（Role）の一意性 | サーフェスは初期はロール未定。初回 commit で `xdg_toplevel` / `xdg_popup` / layer / subsurface 等のどれか1つに確定する。ロール未定のままバッファ付き commit が来たら表示を保留し、既存のロールと異なるロールの要求はプロトコルエラーにする |
| Pending → Current | `attach` / `damage` / `offset` / `set_buffer_scale` 等は pending 状態に入り、`wl_surface.commit` で初めて current へアトミックに反映する。途中状態でテクスチャを差し替えない |
| configure / ack_configure | xdg_surface のサイズ変更は configure で希望値を送り、クライアントの `ack_configure(serial)` を経た commit のバッファサイズで確定する。最初の configure の ack が来るまで map しない |
| バッファ release | テクスチャとして GPU から参照している間は `wl_buffer.release` を送らない。GPU がそのバッファの参照を終えてから release する。クライアントには複数バッファで描き続けてもらう |
| SHM の SIGBUS 対策 | クライアント側が共有メモリを縮小すると読み込み時に SIGBUS で本体が死ぬ。`wl_shm_buffer_begin_access` / `wl_shm_buffer_end_access` で囲み、アドレス取得の成否を必ず確認する |
| 入力検証と DoS 防止 | `width` / `height` が 0 以下や巨大値（例: 16384px 超）、`offset` がバッファ外、`wl_region` の過剰な矩形数などの異常値はプロトコルエラーまたはクリップで拒否する。信用できるのは正規クライアントの正常操作だけではない前提で書く |
| Odin の EGL / GL | `egl.BindAPI(egl.OPENGL_ES_API)` を明示してからコンテキストを作る。関数ロードは `vendor:OpenGL` の `load_gles_up_to`、行列は `core:math/linalg`（`glsl` サブパッケージ）を使う |
| dmabuf の初期範囲（M6 で実装済み・§15） | `eglCreateImageKHR`（`EGL_LINUX_DMA_BUF_EXT`）→ `glEGLImageTargetTexture2DOES` で取り込む。XRGB8888 / ARGB8888・単一プレーン・LINEAR 修飾子のみに絞り、未対応の修飾子はプロトコル仕様の非致命 failed（`create`）または `invalid_wl_buffer`（`create_immed`）を返す |

テクスチャは `TextureHandle` で抽象化し、SHM（RAM のピクセルをアップロードする 2D テクスチャ）と dmabuf（EGLImage 由来のテクスチャ）を同じシェーダーで扱う。
dmabuf が動かない環境や未対応フォーマットでも、SHM 経路だけでコンポジター全体が機能する状態を維持する（公開後のトラブルシューティング用フォールバックになる）。

### 3.2 設定ファイルと配布物の約束

公開ソフトとして「壊れた設定で画面が立ち上がらない」「アップデートで設定が消える」を避けるため、以下を仕様として固定する。

- **フォーマットは TOML に決定**する（選択肢比較はここで終了）。
- **XDG Base Directory に従う**: 読み込み順は `$XDG_CONFIG_HOME/tessera/config.toml`（未設定なら `~/.config/tessera/config.toml`）→ システム既定値 `/etc/xdg/tessera/config.toml` → バイナリ内蔵のデフォルト設定。
- **ライブリロード（安全優先）**: 設定ファイルの変更（またはキーバインドでの手動リロード）で再読み込みする。パースエラーや不正値（存在しないキー名、負のギャップ幅など）がある場合は、**実行中の設定を維持したまま、どの行が悪いかをログと通知（`notify-send` 経由等の外部手段）に出す**。再起動はさせない。
- **ディスプレイマネージャー対応**: インストール時に `/usr/share/wayland-sessions/tessera.desktop` を配置し、GDM / SDDM / greetd 等のログイン画面から他のセッション同様に選べるようにする。セッション起動スクリプトはログ保存・ulimit 設定・環境変数初期化を行ってから本体を `exec` する。
- **クラッシュ時の復旧**: tty 起動時に異常終了しても元の表示マネージャーに戻れるよう、クラッシュハンドラまたはラッパースクリプトで端末状態の復旧とスタックトレースのログ出力を行う。

---

## 4. バックエンドと実機運用

バックエンドは共通の操作（初期化、出力矩形の取得、フレーム予約、最終合成結果の提示、画面↔ウィンドウ座標変換）を持つインターフェースとし、**nested を開発・CI の第一級環境、tty を実機実行環境**として並行開発する。

### 4.1 nested バックエンド（開発・テストの主戦場）

既存の Wayland セッション（GNOME / KDE / Sway 等）の中に `libwayland-client` で1つのウィンドウを開き、それを自分の output として描く。
ユーザーが常用している環境をログアウトせずに本体の動作を確認できるため、バグレポートの再現手順や貢献者の開発環境として重要な位置づけにする。

- 子サーフェスへの入力は、親ウィンドウ上の pointer 座標をカメラ・ビューポート変換して流し込む。
- 子サーフェスの input region / opaque region の扱いを正しく実装する（マウス操作の検証が nested で完結するため）。
- CI では headless な Wayland セッション（例: Weston の headless バックエンドを親にする方法等）を使い、ソケットの起動と基本プロトコルの往復を自動テストで回す（導入は M1 以降の CI 整備タスクとして扱い、本書では実装済みとはしない）。

### 4.2 tty バックエンド（実機・TTY 直接起動）

- **セッション・権限**: `libseat`（logind または seatd バックエンド）で DRM master と input デバイスの fd を取得し、VT の activate / pause に応じてデバイスを開閉する。
- **画面出力**: `libdrm` の atomic modesetting で CRTC・コネクタ・プレーンを設定し、`gbm` のスワップバッファに対して EGL を初期化する。
- **入力**: `libinput` のイベントを `xkbcommon` の状態機械へ通し、修飾キー状態と一緒にクライアントへ送る。

キーコードの約束: libinput から来る evdev キーコード `key` は、そのままの値を Wayland の `wl_keyboard.key` に渡し、**サーバー／クライアントの xkbcommon 状態機械へ渡すときだけ +8** する（Wayland プロトコル上の `wl_keyboard.key` は XKB keycode − 8、つまり evdev キーコードそのもの）。以前の記述「`wl_keyboard.key` に +8 する」は誤りで、既存の nested 実装・`ts_keyboard_send_key` も evdev キーコードをそのまま `wl_keyboard_send_key` に送る実装になっている。
コンポジターのキーバインド判定は xkbcommon で keysym へ変換したものを使い、一致したキーはクライアントへ転送しない（ただしクライアントが grab している場合の扱いは xkbcommon / プロトコル仕様に従う）。

### 4.3 黒画面・復帰不能を防ぐ対策

tty モードで利用者の PC が操作不能になるのが公開 WM の最大の恐怖であるため、次を設計要件にする。

1. **libseat の有効化待ち**: シートが active になる前に KMS/GBM を開始しない。VT 切替で pause（disabled）を受けたら即座に DRM/input デバイスを解放し、復帰時に modeset を張り直す。
2. **ページフリップの再提示**: 現在表示中のフレームバッファは次の提示が完了するまで release せず保持する。page-flip が失敗した場合は前のバッファで再提示を試み、黒いまま停止しないようにする。
3. **最初はフルフレーム再描画**: 損傷矩形（damage tracking）と buffer age の追跡は描画欠けの温床なので、安定するまでは画面全体を毎回描く。負荷が問題になった段階で計測してから最適化を入れる。
4. **確実なクリーンアップ**: 終了シグナルや WM の終了コマンドで、入力デバイス → GBM/EGL → libseat の順に畳んでから TTY を開放する。libseat を閉じることで DRM master 権限が元のセッションへ返る。

---

## 5. プロトコル計画と地雷対策

### 5.1 実装優先順位

| 段階 | 実装するプロトコル | これができると何が動くか |
| --- | --- | --- |
| **P0** 最小表示 | `wl_compositor` / `wl_surface` / `wl_output` / `wl_seat` / `wl_shm`、`xdg_wm_base`（`xdg_surface` / `xdg_toplevel` / `xdg_popup` / `xdg_positioner`）、`xdg-decoration-unstable-v1` | `foot` 等の端末が窓として開き、キー入力できる。装飾はクライアント側（CSD/SSD 交渉）に任せ、タイトルバー自作を先送りする |
| **P1** 日常の最低ライン | `wl_subsurface` / `wl_subcompositor`、`wl_data_device`（コピペ・DND）、`primary-selection`、`zwlr_layer_shell_v1`（wlr-protocols）、`xdg_activation_v1` | 壁紙・パネル（swaybg / waybar）・ランチャー（fuzzel）が既存のまま動く |
| **P2** 日本語と GPU 効率 | `text-input-v3` ＋ `input-method-v2`（仕様書で正確なインターフェース名を確認）、`zwp_linux_dmabuf_v1` | `fcitx5` 等で日本語入力ができる。dmabuf でアプリの画面を零コピーで合成できる |
| **P3** 快適性・発展 | `ext-session-lock-v1`（ロック画面）、`wp_presentation-time`、HiDPI（スケール対応）、`xdg-shell` の関連機能の不足分 | 安全な画面ロック・外部ロック画面ツールの動作、フレーム時刻通知、高 DPI 環境への対応 |

初期の動作確認セットは **`weston-info`（global 確認）・`foot`（端末）・`fuzzel`（layer-shell / positioner）・`fcitx5`（IME）** の4つに固定し、どの段階の回帰でもこの4本で確認する。

### 5.2 必須の地雷対策

1. **ping / pong の生存確認**: コンポジターは `xdg_wm_base.ping` を送り、一定時間（例: 5秒）で `pong` が返らないクライアントを応答なしとして扱う。サーバー側が無限に待たないようにする。
2. **positioner の完全実装**: `xdg_positioner` の anchor / gravity / offset / `constraint_adjustment` を実装しないとメニューが画面外へ出る。座標計算は純粋関数にして単体テスト（`odin test`）で検証する。
3. **シリアルの一元発行**: 入力イベントやフォーカス変更のシリアルは `wl_display_next_serial` で払い出し、独自カウンタを作らない（フォーカス直後の resize 要求の順序検証が壊れるため）。
4. **layer-shell の exclusive zone**: パネルが予約した領域をタイル配置の作業領域（usable area）から差し引く。ランチャーの `keyboard_interactive` 要求に従ってキーボードフォーカスを渡す。
5. **クライアント単位のエラー分離**: プロトコル違反は `wl_resource_post_error` でそのクライアントの接続にだけ返す。`wl_client` 切断時の destroy リスナーで、所有サーフェス・バッファ参照・ポインタ/キーボードグラブ・フォーカス参照を確実に解放する（ダングリングポインタ対策として、WM 側は `wl_surface` やクライアントデータの生ポインタを直接抱え込みすぎない）。

---

## 6. 独自性5つの柱

どの機能も WM の配置コードへ直接埋め込まず、共通の骨格（コンテナツリー・カメラ・スプリング・2 パス合成・モード状態機械）に乗せる。
見た目の独自性は設定で有効・無効を選べるようにし、好みや性能が合わない利用者でも普通のタイリング WM として使えるようにする（公開 WM として重要）。

| 柱 | 設計の芯 | 実装の段階と注意 |
| --- | --- | --- |
| **1. バネ物理** | 論理矩形は即決、見た目の矩形だけをスプリングで補間。ワークスペース切替や隣窓の押し出しも同じパラメータで動かす | M2 で導入。初期は位置に強めのバネ、サイズ変更は控えめな補間にして文字の歪みを抑える。設定で強さを変えられるようにする |
| **2. シェーダー** | 窓ごとに一度オフスクリーン FBO へ描き、そのテクスチャをフラグメントシェーダーで変形・開閉・ブラーして画面へ合成する（2 パス） | M5 で本格化。M2 から「変形なしの通常 blit」1本を通しておき、効果を差し替え可能にする。ブラーは負荷が高いので既定では弱く（または無効）にする |
| **3. 空間表現** | カメラ（中心座標・ズーム）を独立した状態として持ち、俯瞰モードではカメラが引いてワークスペースを一望する | M5。座標変換をワールド↔画面の行列1つに集約し、ヒットテストも必ず逆行列を通す |
| **4. 自作タイルルール** | BSP・マスター/スタック・グリッド等を共通のコンテナ木で表し、配置を純粋関数 `compute_layout(tree, usable_rect)` として書く | M2 で1種類（マスター/スタック または BSP）→ M5 で追加。IO や GL に依存させず `odin test` で網羅的に検証する |
| **5. モード操作** | `通常`・`移動/リサイズ`・`俯瞰`・`レイアウト編集` をモード状態機械で切り替える | M2 で通常＋移動モードから開始。モードごとに枠線色やシェーダー効果を連動させ、「今どのモードか」を視覚的に示す |

---

## 7. ロードマップと公開リポジトリ構成

### 7.1 ロードマップ（完了条件ベース）

| マイルストーン | やること | 完了の目安 |
| --- | --- | --- |
| **M0** 環境とスパイク | MIT `LICENSE` 配置。最小の C シム＋Odin から `wl_display_create` と `wl_compositor` / `wl_output` の global を公開する | 既存の `weston-info` が自分のサーバーに接続し、出力解像度を読める |
| **M1** 最小の1枚（nested） | nested バックエンドで EGL/GLES3 を初期化。P0 プロトコル（xdg-shell・seat・shm）と configure/ack を実装 | `foot` が nested ウィンドウの中で1枚開き、文字入力と終了ができる |
| **M2** タイリングとバネ | コンテナツリー・配置純粋関数・フォーカス管理・モード状態機械（通常＋移動）・スプリング | 複数の `foot` が分割配置され、フォーカス移動やリサイズが滑らかに動く。配置関数の単体テストが通る |
| **M3** 日常の最低ライン | P1・P2 プロトコル（layer-shell、popup、subsurface、コピペ、IME）と TOML 設定（XDG・ライブリロード） | `swaybg` / `waybar` / `fuzzel` が動き、`fcitx5` で日本語入力とコピペができる。設定ミスで落ちない |
| **M4** tty 実機・dmabuf・公開準備 | libseat・DRM atomic・GBM・libinput の tty バックエンド、dmabuf、`.desktop` ファイル、README（英日）・CONTRIBUTING・THIRD_PARTY_NOTICES・インストール手順 | Mesa（AMD）実機の tty から使え、VT 切替・終了・異常終了で元の画面に戻る。第三者が README 通りにビルドできる |
| **M5** 独自性の本実装 | 2 パスシェーダー、空間カメラと俯瞰、複数タイルルール、モード操作の統合 | 5 つの独自性が設定で切り替え可能な形で動き、効果をすべて切れば素直なタイリング WM として使える |

### 7.2 公開用リポジトリ構成（最小）

```text
tessera/                              # 仮称（公開時にリポジトリ名を確定する）
├── README.md                      # 英語を基本とし、特徴・対応環境・制限・ビルド方法・設定例を記載
├── README.ja.md                   # 日本語版 README
├── DESIGN.md                      # 本設計書（Git 管理の正本）
├── LICENSE                        # MIT
├── THIRD_PARTY_NOTICES            # 同梱・生成に使う XML 等の第三者著作権表示
├── CONTRIBUTING.md                # 開発環境（nested）、テスト方法、PR の方針、GPL コード流用禁止のルール
├── .gitignore                     # ビルド生成物・生成コード等を除外
├── build.sh                       # pkg-config 検出 → XML から C コード生成 → C シム静的リンク → odin build
├── assets/
│   └── tessera.desktop               # /usr/share/wayland-sessions/ へインストールするセッションファイル
├── examples/
│   └── config.toml                # コメント付きのサンプル設定（ユーザーの初期設定の元にもする）
├── protocols/                     # wayland-protocols / wlr-protocols の XML（著作権ヘッダー保持）
├── c_shim/                        # libseat/libdrm 等の薄い C ブリッジ
├── src/
│   ├── main.odin                  # 起動引数（--config, --backend 等）・イベントループ
│   ├── config/                    # TOML 読み込み・検証・デフォルト退避（純粋ロジック中心）
│   ├── protocol/                  # global 実装と生成された Odin バインディング（gen/ は .gitignore 対象でも可）
│   ├── wm/                        # コンテナツリー・配置純粋関数・モード状態機械（GL 非依存）
│   ├── anim/                      # スプリング・イージング（純粋 Odin）
│   ├── scene/                     # 描画ノード・カメラ・ヒットテスト
│   ├── render/                    # GLES3・テクスチャ・バッファ寿命・shaders/
│   └── backend/                   # backend.odin / nested.odin / tty/（kms, gbm, seat, input）
└── tests/
    ├── unit/                      # 配置・スプリング・positioner・設定パースの odin test
    └── clients/                   # プロトコルの正常系・異常系を叩く自作テストクライアント
```

ビルドの流れ:
1. `wayland-scanner` で各 XML の server-header と private-code を生成し、ネスト用に必要な client-header / private-code も生成する。
2. C シム側で Wayland インターフェースのディスパッチ（リクエスト関数テーブル）を受け持ち、Odin 側へは C ABI のブリッジ関数として公開する（Odin 側で関数ポインタ表を直接組むより型の齟齬が起きにくい）。
3. C シムと生成 C を `clang` でコンパイルして `libshim.a` にまとめ、Odin から `foreign import` でシステムライブラリと一緒にリンクする。

依存パッケージの例（`pkg-config` 名は共通、パッケージ名はディストロごとに README に書き分ける）:

```bash
# Arch Linux の例（他のディストロ向けは同等の開発パッケージを案内する）
sudo pacman -S --needed base-devel clang pkgconf wayland wayland-protocols \
  libdrm mesa libinput libxkbcommon libseat systemd-libs

# wlr-protocols（layer-shell の XML）は extra/AUR または公式リポジトリから取得する
# Odin は公式配布または信頼できるパッケージで導入する（同名の別パッケージに注意）

# 動作確認用の外部クライアント（実行するだけなら MIT 公開の障害にならない）
sudo pacman -S --needed foot weston swaybg fuzzel fcitx5 fcitx5-im waybar
```

---

## 8. 未解決事項・公開後の課題・正典

### 8.1 残っている仮定と課題

- **Odin・GLES3 は仮決め**: WM コア・配置・物理・positioner 計算を純粋な Odin ロジックに保っているため、途中で言語や描画 API を変えても WM の中核は移植できる。
- **`libwayland-server` の担当範囲**: 内蔵で提供されるのは主に `wl_shm` とメッセージング基盤であり、データデバイスや xdg-shell は自前で書く想定。実装時に global を登録しながら仕様と突き合わせる。
- **dmabuf の GPU・ドライバ差（M6 で対応済み・実機検証は残）**: `zwp_linux_dmabuf_v1`（v3・LINEAR のみ）は実装済みで、WSL（llvmpipe）上で EGLImage GPU 取り込みを確認した（§15）。実機 AMD/Intel GPU でのタイル化 modifier（`DRM_FORMAT_MOD_AMD_GFX9` 等や `I915_FORMAT_MOD_*`）やマルチプレーン／YUV の広告・取り込み、実 TTY/KMS 上でのクライアント（Mesa EGL 経由の dmabuf バッファ）動作確認は引き続き実機課題とする。NVIDIA は初期対象外とし README に明記する。
- **マルチモニター・HiDPI の仕様**: モニターごとの output 管理、スケールの異なるモニター間の移動、`wl_surface` の fractional scale 対応は M4〜P3 の課題として残す。最初の M1〜M3 は単一出力で作る。
- **XWayland の扱い**: 公開後に「Steam や古いアプリが動かない」という要望が最も出やすい。初期は対象外としつつ、内部の `wl_surface` / seat 実装が XWayland のサーバー管理（rootless 窓の xdg_toplevel 相当マッピング）を阻害しないよう依存を分けておく。対応は v1 以降のロードマップで検討する。
- **画面共有（XDG Desktop Portal / PipeWire）**: OBS やブラウザの画面共有には `xdg-desktop-portal` 対応（screencopy 系プロトコル）が必要になる。日常使いの公開 WM では後々重要になるため、P3 以降の候補として記録する。

### 8.2 次の一手

M0〜M6（IME・サブサーフェス・TTY バックエンド実装・2パスシェーダー／カメラ・`zwp_linux_dmabuf_v1`）は完了した（実機 TTY/KMS のみ未検証）。次の一手の候補は次の通り。
1. **実機 TTY/KMS の検証**: AMD／Intel Mesa 実機で `--backend tty` の modeset・ページフリップ・物理入力・VT 切替・終了時 CRTC 復帰を確認し、同環境で Mesa EGL クライアントが dmabuf バッファを送る経路を実測する（実装は M4・M6 済み、§13・§15）。
2. **dmabuf の拡張（必要に応じて）**: 実機ドライバが広告する modifier フィードバック（v4 `zwp_linux_dmabuf_feedback_v1`）・タイル化 modifier の取り込み対応。現状は LINEAR のみ広告するためクライアントは非圧縮 LINEAR バッファにフォールバックする。
3. **公開に向けた残課題**: `.desktop` セッションファイルとインストール手順の整備、サーバーサイドカーソル、XWayland（後回し可）、画面共有用の screencopy／portal 検討。

### 8.3 正典・参考文献

仕様の細部で迷ったら、ブログ記事や既存実装のコードより一次資料を優先する。

- [wayland.app — All Wayland Protocols](https://wayland.app/protocols/): リクエスト順序・エラー条件・バージョン差の正典。
- [Wayland Documentation — Appendix C: Server API](https://wayland.freedesktop.org/docs/html/apc.html): `libwayland-server` の公式リファレンス。`wl_shm_buffer_begin_access` 等。
- [The Wayland Protocol (Wayland Book)](https://wayland-book.com/): global・リソース・シリアル等の仕組みの解説。
- [Linux Kernel Documentation — KMS](https://docs.kernel.org/gpu/drm-kms.html): DRM atomic modesetting と座標・フォーマットの仕様。
- [Odin vendor library](https://pkg.odin-lang.org/vendor/) / [core:math/linalg](https://pkg.odin-lang.org/core/math/linalg/): `vendor:egl`・`vendor:OpenGL`・行列計算の公式 API。
- [Wayland XML 配布元](https://gitlab.freedesktop.org/wayland/wayland-protocols) / [wlr-protocols](https://gitlab.freedesktop.org/wlroots/wlr-protocols): 同梱 XML のライセンス（MIT）と更新元。
- [Weston](https://gitlab.freedesktop.org/mesa/weston) (MIT) / TinyWL (wlroots リポジトリ内, MIT): プロトコル解釈をコードで確かめる際の参考。仕様理解の補助にとどめる。
- [LieraOS/odin-compositor](https://github.com/LieraOS/odin-compositor) / [niri](https://github.com/niri-wm/niri)（ともに GPL-3.0）: 空間表現やバネ設計の**構想のみ**参考。コード・翻訳の流用はしない。

---

## 9. M1 実装の設計記録（nested・SHM・xdg-shell）

### 9.1 ソース構成と責務分担

- `c_shim/server_shim.c`: 子 `wl_display` の生成、内蔵 `wl_shm`（`wl_display_init_shm`）、`wl_compositor` v4 / `wl_region` / `wl_surface`、`wl_output` v3、`wl_seat` v7（keyboard / pointer、xkb キーマップの memfd 配布）、SHM ピクセルコピー（`ts_surface_copy_shm_pixels`）、`wl_event_loop` のシグナルハンドラ、外部 fd／タイマーの登録。互換性のため `wl_subcompositor`（v1）と `wl_data_device_manager`（v3）の最小スタブも公開する。
- `c_shim/xdg_shim.c`: `wayland-scanner` で生成した `xdg-shell` / `xdg-decoration` のプロトコル定義を用いて、`xdg_wm_base` v5（`ping`／`pong`、5秒無応答で当該クライアントのみ切断）、`xdg_positioner`、`xdg_surface`（configure シリアルと `ack_configure` 管理）、`xdg_toplevel`、`zxdg_toplevel_decoration_v1`（`client-side` 指定）を実装する。判断（タイル矩形の計算・フォーカス先の決定）はすべて Odin 側にコールバックで委譲する。
- `c_shim/nested_shim.c`: 親 Wayland サーバーへ `libwayland-client` で接続し、親 `xdg_toplevel` の初期 configure を受け取ってから `wl_egl_window` と EGL／GLES3 コンテキストを作成する。親 `wl_seat`（keyboard / pointer）を監視して `xkbcommon` で keysym・UTF-8・修飾キー状態を計算し、Odin のコールバックへ渡す。
- `src/shim/server.odin`: C シムへ渡すコールバック構造体と外部関数の Odin バインディング。
- `src/render/renderer.odin`: `vendor:egl` と `vendor:OpenGL` を使う GLES3 レンダラ。GLSL ES 3.00 の単色矩形／テクスチャ blit シェーダー、サーフェス ID ごとのテクスチャマップ、premultiplied アルファブレンディングを持つ。
- `src/wm/layout.odin` / `src/wm/wm_state.odin` / `src/anim/spring.odin`: GL・Wayland ライブラリに依存しない純粋 Odin モジュール。マスター／スタックとモノクルの矩形計算、ウィンドウのマッピング状態・フォーカス巡回・キーバインド解決（`resolve_alt_binding`）、スプリング積分を実装し、`odin test` で検証する。

### 9.2 `xdg_toplevel` の状態機械と configure 方針

トップレベル窓は次の状態遷移で管理する。

1. `wl_surface` 作成後、`xdg_surface` と `xdg_toplevel` が作られると `on_surface_created`／`on_toplevel_created` が Odin に届き、状態は `Configuring` になる。
2. Odin は現在の出力サイズとタイルレイアウトから初期矩形を計算して `ts_xdg_send_toplevel_configure` を呼ぶ。状態配列には `TILED_LEFT` / `TILED_RIGHT` / `TILED_TOP` / `TILED_BOTTOM` と（フォーカス時のみ）`ACTIVATED` を含め、**`MAXIMIZED` は含めない**。`MAXIMIZED` を付けると一部のクライアントがサイズ指定を厳密な最大化扱いし、タイル寸法を無視するためである。
3. クライアントが `ack_configure(serial)` を送ると `last_acked_serial` が更新される。（M2 で変更）M1 では ack 前のバッファ commit を破棄していたが、xdg-shell では古い configure への応答バッファを commit する権利があるため、**M2 以降はバッファを破棄せず通常どおり current に昇格させる**。保留する場合でも `wl_surface.frame` コールバックは必ず発火させる。
4. バッファ付きの commit が current バッファとして採用された時点で `Mapped` に遷移し、テクスチャへアップロードして画面に描く。
5. レイアウト変更時は、**クライアントが commit したバッファサイズではなく最後に送信した configure 目標サイズ（`last_cfg_w/h`）**と新しいタイル矩形を比較する（`foot` のようにフォントセル単位へ丸めたバッファを返すクライアントと無限に configure を送り合わないようにするため）。

`xdg-decoration` は `client-side` を返すため、`foot` などのクライアントが自分でタイトルバーや閉じるボタンを描く。tessera 本体は枠線（フォーカス時は水色、非フォーカス時は暗いグレー）だけを描画する。

### 9.3 SHM バッファの寿命とサーフェスへのアップロード

M1 では `wl_drm` / `zwp_linux_dmabuf_v1` を公開しない。これにより Mesa のような GPU クライアントでも dmabuf 経路を選ばず、SHM 経路にフォールバックする。

- クライアントが SHM バッファを commit したら、`wl_shm_buffer_begin_access` で排他制御を行い、`wl_shm_buffer_get_data` / `get_stride` からサーバー側の確保バッファへ行単位でコピーする（`buffer_scale` が 1 より大きい場合はダウンサンプリング）。
- コピーが終わり次第 `wl_buffer_send_release` をクライアントに返し、`end_access` する。クライアントはサーバー側がテクスチャへアップロードするのを待たずに次のフレームへ進める。
- サーバー側のバッファを GL テクスチャへアップロードし、窓矩形へ拡大縮小して描画する。M1 の再描画タイマーは 8ms 間隔で回し、dirty フラグ（`needs_redraw` または `needs_upload`）があるときだけ描画する。

### 9.4 メインループと親 Wayland イベント統合の注意点（検証で得た知見）

実装検証（WSLg / Mesa llvmpipe 上）で、次の2点が重要であると分かった。

1. **サーバー側は `wl_event_loop_dispatch` を直接回す**: 同一プロセス内で親ディスプレイ接続（Mesa EGL を含む）を共有するため、`wl_display_run` の内部ロックを常時保持しない形でイベントループを回し、シグナル（SIGINT / SIGTERM）受信時や終了要求時は 0〜1ms タイマーで wakeup させて確実にループを抜ける。終了時は残存クライアントを `wl_display_destroy_clients` で切断してから `wl_display_destroy` し、ソケットとロックファイルを残さない。
2. **親 `wl_display` の読み取りは `prepare_read` 経由で行う**: Mesa EGL の内部スレッドが `wl_display_prepare_read` を使うことがあるため、親 fd の読み込みは `wl_display_read_events` の直呼びではなく、`wl_display_prepare_read` → 非ブロック `poll` →（読めれば）`wl_display_read_events`＋`wl_display_dispatch_pending`、（別スレッドが読み取り中またはデータなしなら）`wl_display_cancel_read`＋`dispatch_pending` という手順で行う。これで `pthread_cond_wait` のデッドロックやスレッド間競合を回避できる。

また、`wl_seat` のクライアント側リソース（`seat_client`）をリスト管理する際は、各要素の `wl_list` を `wl_list_init` で初期化してから `wl_list_insert` する（リスト全体のスプライス用関数 `wl_list_insert_list` を使わない）。キーボードの `enter` / `leave` / `key` / `modifiers` イベントは必ず、そのキーボードを持つクライアントのサーフェスに対してのみ送る（他クライアントの `wl_surface` ハンドルを渡すと libwayland-server が「compositor bug」として切断する）。

### 9.5 M1 の検証方法と残課題

- 単体テスト: `odin test src/wm`（配置・フォーカス・キーバインド）と `odin test src/anim`（スプリング）が全件通過する。
- 統合検証: `--self-test --spawn-foot` で `foot` を2枚起動し、両方が `ack_configure` → マッピング → タイル配置されること、キー送信でエラー（`compositor bug` 等）が出ないこと、Alt+J のフォーカス移動、Alt+M の `Master_Stack` ↔ `Monocle` 切替、Alt+Q の `xdg_toplevel.close` による1枚クローズ、その後の終了でソケット・子プロセスが残らないことを確認する。
- 残課題（M1 時点）: SHM のみの取り込み（dmabuf 未対応）、`xdg_popup`・サブサーフェスの画面合成未実装、クリップボード／プライマリセレクション未実装（`wl_data_device` はスタブ）、クライアントサイドカーソルのみ。ポップアップについては M2 で解消した（§10 参照）。サブサーフェス合成・コピペ・カーソル・dmabuf は M3〜M4 で解消する。

---

## 10. M2 実装の設計記録（タイリングとバネ）

### 10.1 コンテナツリーと純粋配置（`src/wm/tree.odin`）

- 固定長配列（`MAX_TREE_NODES = 128`）とフリーリストによる二分木 `Container_Tree` を採用し、動的確保や GC を伴わない GL 非依存の純粋 Odin 構造とした。
- 各分岐（`Branch`）は分割方向 `dir`（`Horizontal`：左|右、`Vertical`：上／下）と左（または上）子へ割り当てる比率 `ratio`（0.1〜0.9 にクランプ）を持つ。
- 挿入（`tree_insert`）はフォーカス中の葉を分割し、指定葉がない場合は右端の葉を分割する。削除（`tree_remove`）は対象葉と親分岐を解放し、兄弟ノードを親の位置へ昇格させる。
- 矩形計算は `tree_collect_leaves` の DFS 順に `surface_id` と矩形を対応付ける。`Master_Stack` / `Monocle` は `compute_layout` を使用し、`BSP` はツリー各分岐の `dir` と `ratio` をそのまま辿る純粋再帰関数 `tree_compute_bsp` で計算する。
- 方向フォーカス（`focus_in_direction`）は各矩形の中心座標を基準に、指定方向にある窓のうちユークリッド距離（直交方向のズレに重いペナルティを加算）が最小の窓を選ぶ。
- 移動（`tree_move_focused`）は指定方向に隣接する葉を探して `tree_swap_leaves` で交換し、リサイズ（`tree_resize_focused`）はフォーカス葉までの `left`/`right` の経路を辿って、分岐ごとにフォーカス側が左（または上）にあるかを判定してから `ratio` を増減させる。これにより入れ子の BSP でも「窓の右を広げる」操作の方向が常に正しく一致する。

### 10.2 モード状態機械と枠線表現（`src/wm/wm_state.odin`）

- モードは `Mode`（`.Normal` / `.Move_Resize`）として保持し、キー判定は純粋関数 `resolve_mode_binding(keysym, mode, alt_down, shift_down)` に一元化した。
- `Normal` では `Alt` 押下時のみコンポジターキーバインドとして解釈する（`Alt+Enter` 起動、`Alt+Q` 閉鎖、`Alt+J/K` 巡回、`Alt+矢印` 方向フォーカス、`Alt+M` モノクル、`Alt+B` BSP、`Alt+R` モード遷移）。
- `Move_Resize` は通常モードと異なり、Alt なしの `hjkl`／矢印で移動、`Shift` 付きでリサイズを行い、`Esc` / `Enter` / `r` で退出する。モード中の未割当キーはクライアントへ転送せずコンポジターが消費する（アプリへの意図しない文字入力防止）。
- モードの視覚的表示はフォーカス窓の枠線に連動させる。通常モードは水色（RGB: 0.35, 0.70, 1.0、2px）、`Move_Resize` は琥珀色（1.0, 0.62, 0.15、3px）とし、フォーカス移動なしでも「今モード内にいること」を画面上で判別できる。

### 10.3 バネ物理とサイズ補間の制約

- 各 `Window_Item` が 4 本の `anim.Spring`（`spring_x/y/w/h`）を持つ。論理矩形（タイル目標値）はキー入力の瞬間に `target` として即確定し、描画矩形だけをスプリングで補間する。
- パラメータは設計書 §6 の方針どおり、位置に強め（`stiffness=300, damping=32`、減衰比 ζ ≈ 0.92）、サイズに控えめ（`stiffness=170, damping=28`、ζ ≈ 1.07 でオーバーシュートなし）を採用する。新規マップ窓は初回の論理位置からスタートさせ（`spring_init`）、画面外 `(0,0)` から飛来させない。
- 時計は `redraw_callback` 内で壁時計（`time.now()`）の経過時間 `dt` を取り（上限 200ms でクランプ）、スプリングが 1 本でも `is_settled` でなければ次フレームの redraw を再スケジュールする。`wl_surface.frame` コールバックはクライアントへの描画合図であり、コンポジターのアニメーション時計には使わない。
- **既知の制約**: 現状の 1 パス blit はクライアントがコミットした最新テクスチャを補間後の `rc.w × rc.h` に拡縮して描くため、サイズ変化中は文字が一時的に伸縮する。`foot` は configure 値から高さ方向をフォントセルへ丸めるため（例: 356 → 330）、クライアントの commit サイズとタイル目標サイズには数ピクセルの差が生じる。サイズスプリングが収束してタイル目標に達した後も `record.width/height` がタイル寸法と完全一致するとは限らないが、`rc` と最後の configure 目標は一致する。

### 10.4 `xdg_popup` 合成・`reposition`・解除

- `xdg_positioner` の `size` / `anchor_rect` / `anchor` / `gravity` / `offset` から相対座標 `(x, y)` とサイズを計算する純粋関数 `ts_positioner_compute` を C シムに用意し、`get_popup` 時と `reposition` 時に使用する。
- ポップアップ窓は `Window_Item.is_popup` を持ち、コンテナツリー（`tree_insert`）には入れずタイル配置の対象外とする。描画はタイル窓（非フォーカス → フォーカス）の後に最前面へ薄い暗枠付きで行う。
- `reposition` は C シムで新しい `(x, y, w, h)` を計算して `xdg_popup.configure` と `repositioned(token)` を送り、Odin フック `on_popup_repositioned` で Odin 側の相対位置も更新する。
- ポップアップ解除（`ts_xdg_dismiss_popups`）は現在開いているすべての `xdg_popup` に `xdg_popup.popup_done` を送信する。ヒットテストはスプリング中の見た目の位置を含む `window_screen_rect` を使い、ポップアップを最優先、次にタイル窓（フォーカス窓を優先）の順で調べる。ポップアップ外の左クリックで `ts_xdg_dismiss_popups` を呼び、ポインタイベントはサーフェスローカル座標（`screen - window_origin`）へ変換して送る。

### 10.5 M2 で修正したバッファ・configure の重要な不具合

M2 の複数窓検証（`foot` 3枚並列）で、以下 2 つの原因が組み合わさって窓のテクスチャが古いまま・サイズ 0 になる不具合が起きた。仕様の正本（xdg-shell / wl_surface）に照らして次のように修正した。

1. **ack 前バッファの破棄と frame callback の停止**: M1 では「未 ack の configure がある」と `ts_xdg_on_surface_commit` が新しい SHM バッファを解放して保留していた。その際に `ts_flush_frame_callbacks` が呼ばれない早期 return パスがあり、クライアント（`foot`）が `wl_surface.frame` の完了を永遠に待つ状態になっていた。また `surface_handle_commit` は `current_w` を `has_buffer` から計算するため、保留と無関係な `has_buffer` フラグのリセットで Odin 側 `record.width` が `0` に書き換わる経路があった。**修正**: バッファは ack 状態に関わらず受け入れて current に昇格させる。保留処理を行うコードパスでも `ts_flush_frame_callbacks` を必ず実行する。Odin 側は `has_buffer != 0` のときだけ `record.width/height` を更新する。
2. **フォントセル丸めによる configure 無限ループ**: `foot` は `height = 356` の configure に対し `height = 330`（セル高の倍数）のバッファを返す。そのため「committed バッファサイズ ≠ タイル目標サイズなら configure を送る」という M1 の判定では、無限に resize configure を送り続けていた。**修正**: `last_cfg_w` / `last_cfg_h`（最後に送った configure サイズ）とタイル目標を比較し、タイル配置そのものが変化したときだけ configure を送る。`Move_Resize` モードでのリサイズは、マスター／スタックでは `master_ratio`（0.15〜0.85 にクランプ）、BSP／ツリー配置では該当分岐の `ratio` を更新する。

### 10.6 M2 の検証とテスト用クライアント

- 単体テスト: `odin test src/wm`（8件。ツリーの挿入・削除・BSP 領域収束・方向フォーカス・移動・リサイズ、モード状態機械の遷移と Shift リサイズ判定を含む）と `odin test src/anim`（2件）が全件通過する。
- テスト用クライアント（`tests/popup_client.c`）: 純緑（0,180,60）の 300×200 `xdg_toplevel` と、相対位置 `(20,20)` の純マゼンタ（210,0,210）160×100 `xdg_popup` を持つ最小 Wayland クライアント。`build.sh` が `build/popup_client` としてビルドし、シェルの `foot` に依存せずポップアップの位置・色・スタッキング・`popup_done` を決定論的に検証できる。
- 統合セルフテスト: `--self-test --spawn-foot` は約 20 秒で以下を自動実行し、失敗時は exit code 1 を返す。全工程成功時は `[self-test] PASS` を出力して exit code 0 で終了し、ソケット・子プロセスの残存がないことを確認する。
  1. `foot` 3枚のマッピング、コンテナツリーの葉数（3）、`record.width/height` と `tex_w/tex_h` の一致を検証。
  2. `Alt+M` で Monocle へ切替え、スタック側窓のスプリング位置が目標（`x=0`）へ向かって時間積分されることを検証。
  3. `Alt+B` で BSP 切替、`Alt+R` で `Move_Resize` 入り、Shift+L リサイズ・`j` 移動・`Esc` 退出を検証。
  4. `popup_client` を起動し、ポップアップがマップされて表示された状態でスクリーンショット（`--dump-popup`）を保存後、ポップアップ外クリックで `popup_done` が送られてポップアップが閉じ（`popup_client` は `POPUP_DONE` と `POPUP_CLIENT_EXIT 0` を出力）、状態が `.Popup` 以外へ戻ることを検証。
  5. 元の `foot` へフォーカスして `Alt+Q` を送り、マップ済みトップレベルが 2 枚・ツリーの葉が 2 枚に減ることを検証して終了する。
- 描画の目視・ピクセル確認: `--dump-frame <ppm>`（指定した経過時間 `--dump-at-ms` またはポップアップ表示中のフレーム）で `glReadPixels` から PPM を保存できるようにし、`foot` 3窓のマスター／スタック分割と水色枠線、緑の親窓に重なるマゼンタのポップアップの位置・色が正しいことを画像とピクセル値の双方で確認した。
- 残課題（M3 以降、M2 時点）: サブサーフェスの合成、クリップボード（`wl_data_device` 本実装）・プライマリセレクション、layer-shell（外部バー・壁紙）、IME（text-input-v3 / input-method-v2）、TOML 設定ファイルとライブリロード、dmabuf、サーバーサイドカーソル、TTY/DRM バックエンド。→ **クリップボード・プライマリセレクション・layer-shell・TOML 設定は M3a で解消した（§11 参照）。**

---

## 11. M3a 実装の設計記録（TOML 設定・layer-shell・コピペ）

### 11.1 スコープ分割（M3a / M3b）

M3 を一度に実装すると検証対象が大きくなりすぎるため、次の2段階に分割した。

- **M3a（本節）**: TOML 設定ファイルとライブリロード、`zwlr_layer_shell_v1`（外部バー・壁紙）、`wl_data_device`（クリップボード）と `zwp_primary_selection_device_manager_v1`（プライマリセレクション）。
- **M3b（次段階）**: 日本語 IME（`text-input-v3` / `input-method-v2`、fcitx5 動作確認）と、サブサーフェスの再帰的な位置・合成順序計算（現在は受領バッファの即時 release のみで画面に描いていない）。

### 11.2 TOML 設定とライブリロード（`src/config/config.odin`）

- **純粋 Odin・値型モデル**: `Config` 構造体は固定長バッファ（`[128]u8` 等）のみでヒープ確保を持たないため、パース中の破損やロールバックで寿命管理が壊れない。構文は TOML の必要最小限のサブセット（`[table]`、`[[bindings]]`、文字列・数値・真偽値・コメント・`#rrggbb`）とし、各フィールドに値域検証を入れる（例: `gap` は `0..128`、`master_ratio` は `0.15..0.85`）。
- **行番号付きエラーと全か無かの適用**: `parse_text` は失敗時に `Parse_Error{line, message}` を返す。呼び出し側は成功時のみ `apply_cfg_to_app` で `app.cfg`・`app.gap`・`app.master_ratio`・`app.layout_kind`・スプリングパラメータを差し替え、失敗時は実行中の設定を一切変更しない（タイリング再配置も走らせない）。
- **`[[bindings]]` のブロック単位確定**: `keys` → `action` → `value` のどの順序で現れても、`action = "spawn"` が確定するまで `keys` と `value` を保留バッファに保持し、次のテーブルヘッダまたはファイル末尾でコミットする。これにより `action = "close_focused"` のような非 spawn バインディングが直前の spawn の `value` を上書きしない。
- **ライブリロード経路**: 初回は `--config <path>` → `$XDG_CONFIG_HOME/tessera/config.toml` → `~/.config/tessera/config.toml` → `/etc/xdg/tessera/config.toml` の順に探索する。監視は `wl_event_loop_add_timer` の 400ms タイマーで `os.modification_time_by_path`（mtime ナノ秒）を比較する方式とし、inotify 依存を増やさない。また C シムの `SIGHUP` ハンドラはサーバー停止ではなく登録コールバック（`reload_config_cb`）を呼ぶ形に変更し、`pkill -HUP tessera` でも再読込できるようにした。
- **設定が反映される項目**: `gap`、`master_ratio`、`layout`（`master_stack` / `bsp` / `monocle`）、`[animation]` の `enabled`・`stiffness`（`pos_stiffness` エイリアス可）・`damping`・`size_stiffness`・`size_damping`、`[visual]` の `border_width`・`focus_border_color`、`[modifier]` の `key`（`Alt` / `Super`、内部のキー判定 `resolve_mode_binding` は `mod_down` 引数に一般化）、`[[bindings]]` のターミナル起動（`ts_spawn_command` による `sh -c` 実行）。

### 11.3 layer-shell（`c_shim/layer_shell.c` + `src/wm/layer_shell.odin`）

- **プロトコルとスタック順**: `protocols/wlr-layer-shell-unstable-v1.xml`（MIT, Copyright © 2017 Drew DeVault）を同梱し、`build.sh` で server/client コードを生成する。`zwlr_layer_shell_v1` はバージョン 5 まで公開し、`background` / `bottom` / `top` / `overlay` の 4 レイヤーをサポートする。layer 窓は `Surface_Map_State.Layer` として記録し、**コンテナツリー（`wm.tree_insert`）には一切入れない**（タイル分割を乱さない）。
- **純粋配置と排他ゾーン**: サイズ計算とアンカー位置決定は GL 非依存の `src/wm/layer_shell.odin`（`layer_configure_size` / `compute_layer_rect` / `apply_exclusive_zones`）に置く。両対向アンカー（例: left＋right）が指定され幅指定が 0 なら出力幅へ伸長し、margin と exclusive_zone を考慮して配置矩形を決める。`usable_screen_rect()` は全レイヤーの排他ゾーンを反映した利用可能矩形を返し、タイル配置はこの矩形内だけで計算する。
- **初回 configure と ack のゲート**: layer-surface は初回 `wl_surface.commit` までクライアントがサイズを確定できないため、初回 commit でサーバーが `zwlr_layer_surface_v1.send_configure` を送り、`ack_configure` 後の commit まではバッファを release して frame callback を発火させる保留パス（`ts_layer_on_surface_commit`）へ流す。`xdg_shim.c` の role 検査も、xdg 以外の role（layer 等）は通すよう調整した。描画順は `background` / `bottom` がタイル群の下、`top` / `overlay` がタイル群の上・`xdg_popup` の下となる。ヒットテストも layer の画面上の位置を考慮する。

### 11.4 クリップボードとプライマリセレクション（`c_shim/data_shim.c`）

- **自前で状態機械を実装**: libwayland-server には `wl_data_device` の実装が含まれないため、グローバル `wl_data_device_manager`（v3）と `zwp_primary_selection_device_manager_v1`（v1）の両方を自前実装し、従来のダミースタブを撤去した。DnD（`start_drag`・`enter`・`drop`）は初期スコープ外で、`set_selection`（コピー）と `receive`（貼り付け）を実装する。
- **選択の保持と通知**: サーバーはクリップボードとプライマリそれぞれについて現在の `ts_data_source` と所有者 `wl_client` を保持する。新しい `set_selection` で旧 source には `cancelled` を送り、**所有者以外の全既存デバイス**へ `data_offer`（新リソース id）→ `offer(mime)`（複数 MIME 列挙）→ `selection(offer)` の順にイベントを送る。所有者には `selection` を送らない（プロトコル仕様）。後からデバイスを作成したクライアントには現在の選択を replay する。
- **offer と source の寿命**: `offer_ctx` は `source` への非所有ポインタと source 破棄リスナーを持ち、source が先に破棄されたら `receive` を安全に破棄する（fd をクローズして無視）。キーボードフォーカス移動時にフォーカス先サーフェスを持つクライアントへ現在の選択が見えるようフックを置く。
- **重要な知見 — `send` イベントの fd クローズ責務**: libwayland-server の `wl_resource_post_event` は `h`（fd）引数を内部で `F_DUPFD_CLOEXEC` によって複製し、送信後にクローズするのは**その複製だけ**である。したがってリクエスト `receive` で受け取った元の fd をサーバー側が close しない（あるいは `dup` した fd をさらに残す）と、**コンポジタープロセス内にパイプの書き込み端が残り続け、ペースト側が `EOF` を永久に受け取れない**。`offer_receive` では `send_send(source_res, mime, fd)` を呼んだ直後に必ず元の `fd` を `close(fd)` する形に統一し、これを `/proc/<pid>/fd` の pipe 監視とペースト側の `POLLHUP` で実証した。

### 11.5 M3a の検証結果

- 単体テスト: `odin test src/config`（3件：パース・値域エラー・不正色拒否等）、`src/anim`（2件）、`src/wm`（11件：既存8件＋layer 配置 3件）がすべて通過する。
- 統合セルフテスト（`--m3-test`、テスト用クライアント `tests/m3_client.c`）:
  - TOML のライブリロード（`gap` 10 → 26、`border_width` 2 → 4 が 400ms 監視で自動反映）と、不正値 `gap = 9999` の拒否（前の `gap = 26` を維持し行番号付きログを出力）。
  - layer-shell のパネル（top・高さ 36px・exclusive_zone 40）と背景（4 辺アンカー・1280×720）がともにマップされ、タイル用 usable area が `(0, 40, 1280, 680)` に縮小されること、保存したフレーム（PPM）でパネルが上端に描かれタイル窓がその下に並ぶことを画像で確認。
  - クリップボードとプライマリセレクションの両方で、オーナープロセスからペースト側へ `TESSERA_CLIP_OK_42` がパイプ越しに届き EOF が閉じること（`CLIP_PASTE_OK`・`PRIMARY_PASTE_OK`・`EXIT:0`）。全体として `[self-test] PASS`（exit code 0）。
- 回帰確認: 従来の M2 `--self-test --spawn-foot` も引き続き `[self-test] PASS` で通過する。


---

## 12. M3b 実装の設計記録（サブサーフェス合成・日本語 IME）

### 12.1 サブサーフェス（`c_shim/subsurface_shim.c`・`src/wm/subsurface.odin`）

- `wl_subcompositor` v1 を公開し、`wl_subsurface` の `set_position`・`place_above`・`place_below`・`set_sync`・`set_desync` を実装する。
- 初期状態は **sync**。sync の子サーフェスが `wl_surface.commit` しても直ちには反映せず、`staged_buffer`・`staged_sub_x/y` に保留し、親サーフェスの commit 時（`ts_subsurface_on_parent_commit`）にまとめて昇格させる。入れ子の subsurface は親 subsurface の昇格に連動して再帰的に昇格する。`set_desync` すると保留分を即座に適用し、以後は子の commit を直ちに反映する。
- subsurface はコンテナツリーに入れず、Odin 側では `.Subsurface` 状態の `Window_Item`（`is_subsurface = true`、`sub_parent_id`）として保持し、親の画面座標に `sub_x`/`sub_y` を加算して再帰的に描画する。ヒットテストは親より subsurface を優先し、フォーカスやタイル配置の対象からは除外する。

### 12.2 バッファ寿命の修正（M3b 回帰で発見）

- 既存のサーバー実装は `wl_buffer` の破棄リスナーを持たず、クライアントが `wl_buffer.destroy` を送ると解放後の `wl_resource*` が `sc->current_buffer` に残り、`ts_surface_copy_shm_pixels` が `wl_shm_buffer_get` でクラッシュする可能性があった。`foot` がサブサーフェスの小さなバッファを頻繁に作り直す状況で顕在化したため、サーフェスごとに `buf_trackers` リストを持たせて破棄時に参照をクリアするように修正した。
- あわせて、`pending_buffer` や `staged_buffer` をリリースせずに `current_buffer` へ移動する処理を統一し、同一バッファの二重リリース（クライアントの再利用中破棄）と「バッファを添付しない `set_position` の commit でサイズ・座標が 0 に戻る」不具合を修正した。

### 12.3 日本語 IME（`c_shim/ime_shim.c`）

- **text-input-v3**: `zwp_text_input_manager_v3` → `zwp_text_input_v3`。クライアントの `enable`/`disable` と状態変更を二重バッファで管理し、`commit` のたびに `done(serial)` を返してクライアントの `commit_count` を進める。サーバーがアクティブなテキスト入力を選び、`activate`・`text_input_enter`・`text_input_leave`・`deactivate` を送る。キーボードフォーカス変更・surface 破棄時にも `leave`／IM への `deactivate` を確実に届ける。
- **input-method-v2**: fcitx5 は `done` イベントを受けてから `grab_keyboard` を呼ぶため、`activate`／状態送信とあわせて `done(serial)` を送る。`grab_keyboard` の `keymap` にはサーバーの xkb キーマップを渡し、`key` リクエストは evdev キーコードとして扱う。
- **virtual-keyboard-v1**: fcitx5 が未処理キーを `virtual_keyboard.key` で返すため、この経路は IM グラブを通さず `ts_keyboard_send_key_direct` でクライアントへ直接配送する（経由させると IM → virtual_keyboard → IM の無限ループになる）。
- **commit の serial 検証**: `zwp_input_method_v2.commit(serial)` は「その `input_method` オブジェクトから送った `done` イベントの累計数」と一致する場合のみ適用する（仕様の MUST に相当）。不一致の commit は状態を変更せず破棄する。
- **input-popup-surface-v2**: `zwp_input_popup_surface_v2` でラップされた `wl_surface` は role 5（`.Input_Popup`）として通常のタイル対象にせず、IME が報告するテキスト入力カーソル矩形（`cursor_rectangle`）の下端を基準に画面内へクランプして合成する。

### 12.4 M3b の検証結果

- **サブサーフェス**: `tests/m3b_client.c subsurface` が親ウィンドウ上に子サーフェスを `(50,40)`・`120x80` で配置し、タイルツリー外（`in_tree=false`）かつ正しい位置・サイズ・テクスチャで合成されることを自動検証で確認した。
- **擬似 IM テスト**: `--m3b-test` で擬似 IM（`fake-im`）がキー grab・`set_preedit_string`・`commit_string`（`NIHONGO`）・IME ポップアップ表示を行い、クライアント側で `TI_ENTER`・`TI_PREEDIT`・`TI_COMMIT_STRING`・`TI_DONE` が観測されて `[self-test] PASS`（exit 0）。
- **実 fcitx5＋mozc テスト**: `--m3b-test --fcitx` で実際の fcitx5（5.1.x）と mozc を起動し、mozc へ切り替えて `konnichiha` を1キーずつ送ったところ、`こ` → `こん` → … → `こんにちは` と preedit が進み、`Space` で変換候補窓（input popup surface）がカーソル下に描画（`popup_drawn=true`）され、`Return` で `こんにちは` の `TI_COMMIT_STRING` が届いて `[self-test] PASS`（exit 0）となった。
  - 環境メモ: WSLg 上では fcitx5-mozc が `getsockopt(SO_PEERCRED)` でサーバーの `/proc/<pid>/exe` 実パスが `mozc_server` 自身であることを検証する。テスト用ディレクトリへのシンボリックリンク経由で起動すると実パスが `$FR/usr/lib/mozc/mozc_server` になり mozc クライアントが無通信で切断されるため、検証時は `/usr/lib/mozc/mozc_server` に実ファイルとして配置して確認した。
  - `dbus-run-session` は `XDG_RUNTIME_DIR` のパーミッションが `0700` 以外だと起動に失敗するため、テスト用の 0700 ディレクトリを専用に作成している。また初期 IM が `keyboard-us` から `Trigger Key` だけでは切り替わらない環境があるため、同じ D-Bus セッション内から `fcitx5-remote -s mozc` を実行して確実に切り替えている。
- **回帰確認**: `--self-test --spawn-foot`（M2 相当）と `--m3-test --config <path>`（M3a 相当）はともに `[self-test] PASS`（exit 0）。`src/wm`・`src/config`・`src/anim` の `odin test` も全て成功している。


---

## 13. M4 実装の設計記録（TTY 実機バックエンド・外部バー／シェル互換）

### 13.1 TTY バックエンド（`c_shim/tty_shim.c` / `c_shim/tty_shim.h`）

- **起動方法**: `tessera --backend tty`（または `--tty`）。指定しない場合は従来どおり nested（既存 Wayland セッション内の窓）で起動する。`tessera --dry-run-tty` はモードセットを行わず、libseat・DRM コネクタ・udev input デバイスの検出状況を診断出力する（診断完了で exit 0）。
- **セッションと権限（libseat）**: `libseat_open_seat` でシートを開き、`enable_seat` で active になるまで（最大 10 秒）ポーリングで待つ。active になる前には DRM／GBM／libinput の初期化を開始しない（タイムアウト時は exit コード付きで安全に終了）。DRM ノードは `libseat_open_device` 経由でのみ開き、入力デバイス（`libinput` の `open_restricted`）も同様に `libseat_open_device` で開く。`disable_seat`（VT 切替等）では即座に `libinput_suspend` を呼び、保持している GBM バッファの参照を返し、`libseat_disable_seat` で DRM master を手放す。`enable_seat` で `libinput_resume` と再 modeset（`modeset_done=0`・再描画要求）を行う。
- **モード選択と atomic KMS**: 接続中（`DRM_MODE_CONNECTED`・モードあり）のコネクタを探し、希望解像度（未指定時は preferred モード）に合うモードを選ぶ。`drmModeGetCrtc` で元の CRTC 状態を保存（`saved_crtc`）し、終了時に `drmModeSetCrtc` で復元する。`DRM_CLIENT_CAP_ATOMIC` を有効化してプライマリプレーンのプロパティ ID（`FB_ID`/`CRTC_ID`/`SRC_*`/`CRTC_*`）を取得し、`drmModeAtomicCommit`（初回は `DRM_MODE_ATOMIC_ALLOW_MODESET`、以降は `DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT`）で提示する。`EBUSY` 等で nonblock コミットが拒否された場合はブロックコミットへフォールバックし、atomic が使えない環境では legacy `drmModeSetCrtc` へフォールバックする。
- **GBM / EGL / GLES3**: `gbm_create_device(drm_fd)` の上に `gbm_surface_create`（`GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING`、ARGB8888 または XRGB8888）を作り、`eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL)` → `eglInitialize` → `EGL_OPENGL_ES3_BIT` の config で `eglCreateContext` と `eglCreateWindowSurface` を作成する。表示時は `eglSwapBuffers` 後に `gbm_surface_lock_front_buffer` で BO をロックして `drmModeAddFB2`（BO ごとに FB キャッシュ）で提示する。
- **バッファ寿命とページフリップ**: `page_flip_handler2` イベントで `flip_pending` をクリアし、表示中の `front_bo` 以外のロック済み BO を `gbm_surface_release_buffer` で GBM へ返す。`page_flip_pending` 中に新たな描画要求が来たら `needs_redraw=1` を立てるだけにし、フリップ完了後に再描画する。常に全画面を描き直す（damage tracking なし）。DRM fd への読み出しは `drmHandleEvent` で行い、16ms の redraw タイマーで保留描画とフリップ完了の取りこぼしを処理する。
- **入力とキーボード**: `libinput_udev_create_context` を作り、`libseat_seat_name` で `libinput_udev_assign_seat` に割り当てる。キーイベントはサーバーの xkb キーマップから作った `xkb_state`（compositor 側のショートカット判定用）へ `key + 8` で流し、`wl_keyboard` へは evdev キーコード `key` を `ts_keyboard_send_key` で送る。ポインタの相対／絶対移動・ボタン・スクロール（`value120` 経由）は nested と同じフック（`ts_tty_hooks`）に流して共通のヒットテスト／フォーカス処理に乗せる。
- **クリーンアップと VT／クラッシュ時の復帰**: 終了経路は① WM 終了キーバインド（`Ctrl+Alt+Q` に加え、従来の `Ctrl+Alt+Esc` / `Ctrl+Alt+Backspace`）、② `SIGINT`/`SIGTERM`（`ts_server_run_loop` の停止シグナルでループ脱出後に `ts_tty_destroy` を呼ぶ）、③ libseat のエラー／切断（ループ停止）の3系統。`ts_tty_destroy` は libinput を unref して入力を止め、EGL/GBM を破棄する前に保存した `saved_crtc` を `drmModeSetCrtc` で復元し、全 FB（`drmModeRmFB`）・BO・`mode_blob` を解放してから `libseat_close_seat` で master を返す。VT 切替は `Ctrl+Alt+F1..F12` で `libseat_switch_session` を呼ぶ。

### 13.2 出力サイズの動的化と `zxdg_output_manager_v1`

- `ts_server` に `out_w` / `out_h` と全 `wl_output` リソースを追跡するリスト（`output_resources`）を持たせ、TTY 起動時の実モード解像度や nested のリサイズに合わせて `wl_output.mode`・`zxdg_output_v1.logical_size`・layer-shell の 0 幅／高さ決定・最大化サイズ・positioner の親サイズを更新する（`ts_server_set_output_size`）。
- `protocols/xdg-output-unstable-v1.xml`（v3）を同梱し、`zxdg_output_manager_v1` を `c_shim/xdg_output_shim.c` で実装した（Waybar・GTK4 等が出力名／論理サイズの取得に必要とする）。著作権表示は `THIRD_PARTY_NOTICES` に追加済み。

### 13.3 Waybar / Quickshell の表示問題と恒久修正（フレームコールバックの延期）

- **症状と切り分け**: Waybar は layer としてマップされる（1280x34）ものの画面に何も描かれず、Quickshell は正しく表示された。`wl_surface` に添付された SHM バッファとテクスチャを調べると文字ピクセルは含まれており、また一時的に赤単色で描くとその領域だけ正しく赤くなったため、配置や描画パイプラインではなく **フレームのタイミング（バッファのライフサイクル）** が原因と特定できた。
- **原因**: 従来 `surface_handle_commit` が `commit` 処理内ですぐに `wl_callback_send_done` で `wl_surface.frame` コールバックを完了していた。このため GTK（Waybar）が `done` を受けて次のフレームへ直ちに再描画し、compositor が 8ms タイマーで画面を再描画する前に SHM バッファの中身が上書き（あるいはクリア）されてしまっていた。
- **修正**: layer-shell の初期 configure 待ち／フォーカス外などの保留パスを除き、通常の `commit`（トップレベル・確定済み layer・サブサーフェス・IME ポップアップ）では `frame_cb_deferred` フラグを立てるだけにする。compositor が `redraw_callback` で実際にフレームを描画して `swap_buffers` を済ませた直後に `ts_server_complete_frame_callbacks` を呼び、commit からこのフレームで提示されるまでに集まった全 `wl_surface.frame` へ `done` を送る。これによりクライアントはコンポジタがそのバッファを取り込むまで次の描画を始められない。あわせて `--dump-at-ms` のフレーム保存は redraw 駆動に依存しない専用タイマー（250ms 間隔）でも行えるようにした。

### 13.4 Waybar / Quickshell の検証結果（nested・WSLg 上）

- テスト環境: Ubuntu 26.04.1 LTS（WSL2 / WSLg）、Waybar `0.15.0-1`、Quickshell `0.3.2ppa1`（`avengemedia/danklinux` PPA）。ライブラリは専用ディレクトリへ展開して `LD_LIBRARY_PATH` を分離し、tessera 本体のライブラリと混ぜないようにしている。
- **Waybar 単独**: `layer=top`・`anchor=13`・`1280x34`・`#202833` 背景でマップされ、上端に時計（`18:25` 等）と CPU／メモリ表示が **目視・ピクセル検査の両方で正しく描画された**（フレームコールバック延期の効果で、それまで起きていた文字領域の欠落が解消）。
- **Quickshell 単独**: 1 枚のみの `PanelWindow`（top・36px）で "Quickshell on tessera" が表示されたほか、top（`#2a3b4d`）と bottom（`#3b2a4d`）の 2 枚同時表示でもそれぞれの文字列（"Quickshell TOP bar - running on tessera" / "Quickshell BOTTOM bar - running on tessera"）が正しく描画された。
- **Waybar＋Quickshell 同時**: Waybar（top・`#202833`）と Quickshell（bottom・`#3b2a4d`）を同時起動し、上段に Waybar の時計／CPU／メモリ、下段に Quickshell の文字列が **同時に表示されること** を保存した PPM 画像で確認した。終了・プロセス終了処理も正常でクラッシュはない。
- **クリップボード（`data_shim.c`）**: selection offer をサーバー側で勝手に破棄せず（`data_offer` → `offer` → `selection` を送った後の offer の寿命はクライアント側に任せる）、フォーカス外の data device にも現在の selection offer を配るように調整した。これで Quickshell の Qt Wayland クライアント側が `QWaylandDataOffer` 破棄時に NULL 参照で SEGV する問題を解消し、かつ従来の `--m3-test`（クリップボード＆プライマリの送受信）も引き続き PASS する（`subsurface_screen_origin` のトップレベル親到達時の真偽値バグ 1 件も修正済み）。

### 13.5 M4 の検証結果と未検証の範囲（重要）

- **検証済み（WSL 環境）**:
  - `libseat` / `libdrm` / `gbm` / `libinput` / `libudev` をリンクした `build.sh` 全体（C シム＋ Odin 本体＋テストクライアント）が **警告レベルのみでビルド成功** する。
  - `--dry-run-tty` が動作し、WSL の仮想 DRM ノード（`/dev/dri/card0` だが接続コネクタ 0 個）と udev input デバイス数（0）を診断して正常終了（exit 0）する。
  - `--backend tty` を実 DRM コネクタのない WSL 環境で実行すると、クラッシュせず安全に終了する（exit 1）。具体的には WSL の libseat では `enable_seat` が発火しないため 10 秒の有効化待ちでタイムアウト（code=-11）して終了する（座席が active になる構成でコネクタが無い場合は `no connected DRM output found`、code=-3 で終了する）。
- **未検証（環境の物理制約）**: この開発・検証に使った WSL2 環境には実 DRM コネクタ（KMS）・`/dev/input` の物理入力デバイス・passwordless sudo が存在しないため、**実 TTY 上での modeset／GBM 画面表示・物理キーボード／マウス入力・VT 切替（`disable_seat`/`enable_seat`）・実機でのシグナル終了時の CRTC 復帰は未実測**である。したがって M4 は「TTY バックエンドの実装とビルド・診断・異常環境での安全終了確認完了」であり、**AMD／Intel の実機 TTY での動作確認**が引き続き残課題である（dmabuf＝`zwp_linux_dmabuf_v1` の実装自体は後続の M6 で完了し、§15 に記録する）。
- **回帰確認（すべて PASS）**:
  - `--self-test --spawn-foot`（M2）: PASS（exit 0）
  - `--m3-test --config ...`（M3a・ライブリロード／layer-shell／クリップボード）: PASS（exit 0）
  - `--m3b-test`（擬似 IM・サブサーフェス）: PASS（exit 0）
  - `--m3b-test --fcitx`（実 fcitx5＋mozc による日本語入力・変換候補窓描画）: PASS（exit 0）
  - `odin test src/wm`（12 件）・`odin test src/config`（3 件）・`odin test src/anim`（2 件）: すべて PASS

---

## 14. M5 実装の設計記録（2パスシェーダー・空間カメラ・Grid・4モード）

### 14.1 2パス FBO 合成と `[effects]`（柱 2: シェーダー）

- `src/render/renderer.odin` に `Offscreen_Target{fbo, tex, w, h}` のプール（`offscreen: map[u64]Offscreen_Target`）を追加し、窓（`key = surface_id`）ごとに専用の FBO を再利用する。テクスチャの確保・`TexImage2D` は新規作成時とサイズ変更時のみで、毎フレームの再確保を行わない（メモリ再割当の抑制）。
- 手順:
  1. `begin_surface_offscreen(r, key, tex_w, tex_h)` で FBO を bind し `glViewport(0,0,tex_w,tex_h)`・透明クリア。ターゲットサイズ `(tex_w, tex_h)` を `screen_w/screen_h` に渡すことで、既存の `draw_rect_tex` をそのままオフスクリーン内へ描けるようにした（NDC 変換がターゲット解像度基準になるため）。
  2. オフスクリーン内へ窓テクスチャと、それに紐づくサブサーフェス群（`draw_subsurfaces_mapped`）を描く。foot のように装飾（タイトルバー）や影を複数の subsurface に分けて描くクライアントがあるため、親テクスチャと同じスケール・原点へマッピングして FBO にまとめることで、窓全体を1枚のカードとして角丸・スケール・減光できる。単純に画面座標の subsurface を後から上描きすると縮小・角丸が崩れるため、この統合が必要だった。
  3. `end_surface_offscreen` でデフォルト FBO（`0`）と画面 viewport へ戻し、`blit_surface_fbo`（専用 `fx_program`）で画面へ合成する。
- フラグメントシェーダー（`FX_FRAGMENT_SHADER_SRC`）:
  - **SDF 角丸**: `u_srcpx` にはソースではなく画面上の描画先矩形サイズ `(w, h)` を渡し、ローカルピクセル座標 `v_local_px` から符号付き距離を求めて `smoothstep(-0.75, 0.75, dist)` でアンチエイリアス付きマスクを作る。ズーム・縮小時も角丸半径が画面上のピクセルで正確になる。窓の外枠（border）側も同じ `zoom_k` スケールの半径を使う。
  - **UV の向き**: FBO 内に描いた内容は `pos.y = 0`（画面上端）が GL の `v = 1` に来るため、画面側で上から下へ描く FX 頂点シェーダーでは `v_uv.y = mix(u_uv.y, u_uv.w, 1.0 - pos.y)` と反転させる。これを忘れると上下反転した窓が合成される（実際に初回検証で反転を検出し修正した）。
  - **ブラー**: `u_blur > 0` のとき 9 タップ（中心 0.24、軸方向 0.12×4、斜め 0.07×4）で窓コンテンツ自体をぼかす（背景の背後ぼかし blur-behind ではない点に注意）。既定では `blur = false`（負荷と文字の可読性のため）。
  - **premultiplied アルファ**: 最終出力は `out_color = acc * (u_alpha * mask)` で乗算済みアルファとしてブレンドする。非選択窓の減光（Overview で `alpha *= 0.72`）やオープンフェードもこの 1 箇所で処理する。
- `[effects]` 設定（`src/config/config.odin`）:
  - `enabled`（既定 `true`）: `false` なら FBO を経由せず従来の直接 1 パス描画（`draw_rect_tex`）のみに戻る。シェーダー効果を切れば通常のタイリング WM と同じ描画経路になる（M5 の完了条件）。
  - `corner_radius`（既定 `10`、`0..64`）、`blur`（既定 `false`）、`blur_strength`（既定 `4.0`、`0.5..16`）、`open_fade`（既定 `true`）。
- **open_fade**: 新規マップ窓には専用のバネ `open_spring`（`0 -> 1`）を持たせ、進行度 `t` から `alpha = 0.25 + 0.75*t`、`scale = 0.94 + 0.06*t` を算出する。窓の中心を基準にスケールするため、レイアウト確定位置をずらさずにフェードインできる。`open_fade = false` または `enabled = false` なら `alpha = 1, scale = 1` に固定する。

### 14.2 空間カメラと Overview（柱 3: 空間表現）とヒットテスト

- `src/scene/camera.odin` に純粋関数を実装:
  - `Camera{cx, cy, zoom, out_w, out_h}`: `screen = (world - center) * zoom + out/2` のアフィン変換。
  - `world_to_screen_pt` / `screen_to_world_pt`（逆変換）/ `world_to_screen_rect` / `screen_to_world_rect`。
  - `fit_bounds_camera` と `fit_viewport_camera`（パネル等を除いた usable area 内にワークスペース外接矩形をマージン付きで収める中心・ズームを解く）。
- カメラの `out_w`/`out_h` は毎フレームのスプリング更新時に実出力サイズを反映する（未設定だと変換が 0 スケールに潰れる）。
- カメラのパラメータ（中心 `cx, cy` とズーム `zoom`）はそれぞれ独立したスプリング（`cam_sx`, `cam_sy`, `cam_sz`）で補間する。ズームの剛性は `pos_stiffness * 2.5`、減衰は `pos_damping * 1.4` とし、安定到達を速くした。**補間継続フラグ `cam_active` を `any_active` に合成して `app.springs_dirty` へ返す**（初回実装では返り値にカメラバネが含まれず、`springs_dirty` が窓バネの状態で上書きされてカメラ補間中に再描画が止まる不具合があった。修正後は約 1 秒で `z = 1.000 -> 0.733` へ収束する）。
- **Overview モード**（`Alt+V` で入場）:
  - カメラターゲットは全マップ窓（`spring_*.target` の論理タイル矩形）の外接矩形を usable area にマージン 96px で収める `fit_viewport_camera` の結果に、最大ズーム上限 `0.80` を掛けたもの。
  - 非選択窓は `alpha = 0.72` に減光し、選択中の窓（`app.focused_id`）だけを明るく保つ。パネル・バー（layer-shell）は画面固定でズーム対象外とする。
  - `h/j/k/l` または矢印キーで選択ハイライトを動かす。このとき `app.focused_id`（視覚ハイライト）だけを変更し、クライアントへの Wayland キーボードフォーカスはまだ移さない。`Enter`／左クリック／`Alt+V`（`.Overview_Select`）で確定して `exit_overview(true)`（選択窓へフォーカス確定・カメラを 1 倍へ復帰）、`Esc`（`.Overview_Cancel`）で `exit_overview(false)`（入場前の `overview_saved_focus` へ復帰して閉じる）。
  - Overview 中はモーダルとして未割当キーをクライアントへ流さない。マウスホイールは無視し、左クリックは `ptr_hit_test_cam` で選んだ窓を即座に確定フォーカスする。
- **ポインタの逆変換**: 通常時の `ptr_hit_test` はスクリーン座標を `scene.screen_to_world_pt(app.cam, ...)` でワールド座標へ戻してからタイル窓を判定する（layer 面は画面固定のためスクリーン座標のまま判定）。サーフェスローカル座標（`surf_x/surf_y`）も同じ逆変換後のワールド座標から引くことで、ズーム状態でもカーソル位置とクライアント入力位置が一致する。Overview 中は画面上に縮小表示された窓の矩形（`visual_screen_rect`）とスクリーン座標を直接比較して選ぶ。
- サブサーフェスは `draw_subsurfaces_mapped` で親窓の描画矩形にマッピングされるため、Overview の縮小表示でも装飾や子面が親窓から浮かない（旧 `draw_subsurfaces_for` は画面絶対座標で描くため縮小時に位置が合わない問題があった）。

### 14.3 Grid 配置（柱 4: 自作タイルルール）

- `Layout_Kind`／`config.Layout_Style` に `Grid` を追加し、TOML `[general] layout = "grid"` および `Alt+G`（`.Toggle_Grid`）での切替（`Grid` ↔ `Master_Stack`）に対応した。
- 配置は純粋関数 `compute_layout(ids, area, .Grid, out)`:
  - 列数 `cols` は `cols*cols >= n` を満たす最小整数（近方形グリッド）、行数 `rows = ceil(n / cols)`。
  - 各セルの幅・高さは `(area - (cols-1)*gap) / cols`、`(area - (rows-1)*gap) / rows`。左上から行優先で並べ、最後の行が空いた場合は左詰めとする（4 枚なら 2×2、3 枚なら上 2・下 1 の 2×2 セル占有）。
  - `tree.odin` の `tree_compute_rects` は `.Master_Stack, .Grid` を同じ `compute_layout` 経路へ流す。`main.odin` の `compute_tiled_rects` も `.Monocle` と同様にマップ順の `ids` で `compute_layout(..., .Grid, ...)` を呼ぶ。

### 14.4 Layout_Edit モードと 4 モードの色分け（柱 5: モード操作）

- `wm.Mode` に `Overview`・`Layout_Edit` を追加し、`resolve_mode_binding` を 4 モード対応に拡張した。
- `Layout_Edit`（`Alt+L` で入場）: 通常モードで扱いにくい「リサイズ操作の反復」を独立モードに切り出したもの。修飾キーなしの `h/l`（`Shift` なし）で水平分割の縮小・拡大、`j/k` で垂直分割の縮小・拡大（Master_Stack では `master_ratio` の変更、それ以外は `wm.tree_resize_focused` による対象ブランチの `ratio` 変更）を行う。`Esc`／`Enter`／`Alt+L` で `Normal` に戻る。モード中は未割当キーをクライアントへ流さない。
- `mode_accent_color()` にモード別の枠線色を集約:
  - `Normal`: 設定の `border_normal`（既定 `#59b3ff`、水色）
  - `Move_Resize`: 琥珀色 `(1.0, 0.62, 0.15)`（フォーカス枠幅 +2px）
  - `Overview`: 紫 `(0.74, 0.48, 1.0)`（フォーカス枠幅 +2px）
  - `Layout_Edit`: 緑 `(0.35, 0.88, 0.48)`（フォーカス枠幅 +2px）
- あわせて `wm/tree.odin` の `tree_compute_rects` が `switch kind` で `.BSP` を網羅していなかったコンパイラエラー（`odin test` で検出）を修正し、`case .BSP` では `tree_compute_bsp` へフォールバックするようにした。

### 14.5 M5 の検証結果（WSL2 / WSLg nested・llvmpipe）

- 単体テスト（`odin test`）: `src/wm` 15 件（Grid 2 件・M5 バインド 1 件を追加）、`src/config` 5 件（`[effects]` 有効・無効・範囲外拒否の 2 件を追加）、`src/anim` 2 件、`src/scene` 4 件（カメラ正逆変換・bounds フィット・矩形逆変換・usable area フィット）— **すべて PASS**。
- M5 専用統合セルフテスト `./build/tessera --m5-test`（約 14 秒、終了コード 0、`[self-test] PASS`）:
  1. `foot` を 4 枚 spawn し `[effects]` 有効（`corner_radius = 14`）の 2 パス FBO 合成画面を保存（`/tmp/m5_1_effects.ppm`）。2 パス描画回数 `fx_draws_last_frame = 4`（直描き `direct = 0`）を確認。続けて `blur = true`（`blur_strength = 3.0`）の 9 タップブラー経路も描画して保存（`/tmp/m5_1b_blur.ppm`）。保存画像を目視し、テクスチャの上下向き・文字・角丸・ブラーが正しいことを確認した。
  2. `Alt+V` の解決（`.Toggle_Overview`）で Overview へ入場し、カメラバネが `zoom = 0.733` へ収束すること、逆変換 `screen_to_world_pt` で選んだ窓の画面中心がワールド中心へ戻ることを検証。俯瞰画面（紫枠・非選択窓減光）を `/tmp/m5_2_overview.ppm` へ保存し目視確認。
  3. `l` キー（`.Focus_Right`）で Overview 内の選択を移動し、モードを維持したまま `Enter` で確定して `mode == .Normal`・選択窓がフォーカスされること、`cam_target_z == 1.0` に戻ることを検証。
  4. `Alt+G` で `.Grid` に切り替わり、`compute_tiled_rects` が 4 つの非退化 2D セル（異なる x 座標が 2 種・y 座標が 2 種）を返すことを検証。`/tmp/m5_3_grid.ppm` を保存し 2×2 グリッドを目視確認。
  5. `Alt+L` で `.Layout_Edit` に入り、枠線色が緑（G > R かつ G > B）であること、`l` キーでフォーカス窓の横幅が変化すること（検証ログでは `314.0 -> 339.1`）を確認して `/tmp/m5_4_layout_edit.ppm` を保存。`Esc` で `Normal` に戻ることを確認。
  6. `[effects] enabled = false` に切り替えると 2 パス描画が 0・直描きが 4 に切り替わることを検証し `/tmp/m5_5_no_effects.ppm` を保存。
- 既存回帰テスト（M5 変更後・全て PASS、終了コード 0）:
  - `--self-test --spawn-foot`（M2 タイリング・バネ・モード・ポップアップ・閉窓）: PASS
  - `--m3-test --config /tmp/tessera-m3-test.toml`（M3a ライブリロード・layer-shell・排他ゾーン・クリップボード）: PASS
  - `--m3b-test`（M3b 擬似 IM・サブサーフェス）: PASS
  - `--m3b-test --fcitx`（実 fcitx5 + mozc による日本語 preedit/commit）: PASS
- **既知の制約**:
  - ブラーは背景（背後の窓・壁紙）をぼかす blur-behind ではなく、対象窓コンテンツへの 9 タップの簡易ブラーである。高コストなピラミッド多重パスブラーは実装していない。
  - 2 パス FBO では SHM テクスチャを一度 `tex_w × tex_h` のオフスクリーンに描いてから拡縮するため、縮小時（Overview）はタイトル文字がやや小さくなる（線形フィルタで補間）。
  - M4 の実機 TTY/KMS 検証・XWayland は引き続き未解決の課題（§13.5 参照）。dmabuf（`zwp_linux_dmabuf_v1`）は M6 で実装済み（§15 参照）。

---

## 15. M6 実装の設計記録（`zwp_linux_dmabuf_v1`・dmabuf 取り込み）

### 15.1 プロトコル公開と作成フロー（`c_shim/dmabuf_shim.c`）

- **広告バージョンは v3** に固定する（XML 自体は `protocols/linux-dmabuf-v1.xml`＝version 5 を `wayland-scanner` で生成し、`THIRD_PARTY_NOTICES` に著作権表示を追記済み）。理由は v4 の `get_default_feedback`／`get_surface_feedback`（`zwp_linux_dmabuf_feedback_v1` による tranche フィードバック）を未実装のまま広告しないため。v3 までなら `format` イベントと v3 の `modifier` イベント（hi/lo 32bit 分割）＋ `create_immed` で完結する。万が一クライアントが v4 のリクエストを呼んだ場合は `WL_DISPLAY_ERROR_INVALID_METHOD` で拒否する。
- **広告するフォーマットと修飾子**: `DRM_FORMAT_ARGB8888`・`DRM_FORMAT_XRGB8888`（DRM fourcc であって `WL_SHM_FORMAT_*` ではない点に注意。`ARGB8888 = 0x34325241`、`XRGB8888 = 0x34325258`）と `DRM_FORMAT_MOD_LINEAR`（`0`）のみ。
  - LINEAR のみ広告する理由: WSL／ソフトウェアレンダリング環境では `memfd` 等のリニアバッファが主であり、またタイル化・圧縮 modifier は GPU ごとの対応表と `dma_buf` 側のフラグが必要で、誤広告するとクライアントが読めないバッファを作るリスクが高いから。広告リストを絞れば Mesa／GTK／Qt はサポート済みフォーマット＋LINEAR でバッファを作るか、非対応と判断して `wl_shm` にフォールバックする。
- **`zwp_linux_buffer_params_v1` の寿命と検証**:
  - `params` はプレーン情報（最大 4 スロット）を保持し、`add` で渡された fd の所有権を受け取る。プロトコル規約により **`add` のエラー時も fd は受け手が close する**（`plane_idx` 範囲外・`plane_set` 重複・`already_used` の各エラーでも close してから `post_error` する）。`params` のデストラクタ（`params_dtor`）で残りの fd をすべて close し、リークを防ぐ。
  - `create`／`create_immed` 共通の検証（`validate_dmabuf_params`）:
    - 不正な引数（クライアントの明示的なバグ）は**致命的プロトコルエラー**: `INVALID_DIMENSIONS`（w/h が 0 以下・8192 超）、`INVALID_FORMAT`（未対応 fourcc、または `Y_INVERT` 以外のフラグ＝`INTERLACED`／`BOTTOM_FIRST`）、`INCOMPLETE`（プレーン 0 未設定やプレーン 1..3 の混在）、`OUT_OF_BOUNDS`（stride が `w*4` 未満・4 バイト未整列・offset 未整列・`offset + stride*h` が `fstat` サイズ超過）。`ALREADY_USED`（2 回目の create）もエラーにする。
    - 未広告（非 LINEAR）の modifier はクライアントのバグとは限らない実行時共有失敗なので、**`create` では非致命の `failed` イベント**を送ってクライアントに別経路（SHM 等）を選ばせる。**`create_immed` には `failed` イベントがないため、仕様通り `INVALID_WL_BUFFER` のプロトコルエラー**とする。
  - 成功時は`wl_resource_create(client, &wl_buffer_interface, ...)` で `wl_buffer` を作り、独自の `wl_buffer_interface`（`destroy` のみ）を `wl_resource_set_implementation` に設定し、`dup` した fd・寸法・内部フォーマット（0=ARGB, 1=XRGB）・stride・offset・`y_invert` を user_data に持たせる。`create` は `created` イベントで `wl_buffer` の新規 ID を返し、`create_immed` は指定 ID にそのまま作る。生成された `wl_buffer` の破棄時に fd を close する（`dmabuf_wlbuf_dtor(struct wl_resource *)`）。
  - `wl_resource_instance_of(buf, &wl_buffer_interface, &dmabuf_buffer_impl)` で独自 dmabuf バッファかを判定する（`wl_resource_get_implementation` は libwayland に存在しない API であるため使わない）。

### 15.2 `wl_surface.attach` とテクスチャ取り込み（GPU 優先・CPU フォールバック）

- `server_shim.c` の `surface_handle_attach` は従来 `wl_shm_buffer_get` が NULL だと拒否していたが、`ts_dmabuf_is_buffer(buffer)` が真なら `ts_dmabuf_buffer_size` から幅・高さを取り、通常の SHM と同じ寸法検証・`pending_w/h`（`scale` 割り）計算・commit 時の `current_buffer` 反映に乗せる。commit 後の `on_surface_committed` フックもそのまま呼ばれる。
- レンダラ側（`src/main.odin` の `redraw_callback` 内アップロードループ）は、`ts_surface_is_dmabuf_current` が真なら次の順で処理する:
  1. **GPU ゼロコピー取り込み（`ts_dmabuf_import_to_texture`）**: 現在の EGL コンテキストから `EGL_EXT_image_dma_buf_import` の有無を `eglQueryString` で確認し、`eglGetProcAddress` で解決した `eglCreateImageKHR`／`eglDestroyImageKHR`／`glEGLImageTargetTexture2DOES`（Odin の `vendor:egl` に dmabuf 用の定数・関数型が揃っていないため C シム側で `<EGL/eglext.h>`・`<GLES2/gl2ext.h>` を使って実装する）を呼ぶ。属性には `EGL_WIDTH`/`EGL_HEIGHT`/`EGL_LINUX_DRM_FOURCC_EXT`/`EGL_DMA_BUF_PLANE0_FD_EXT`/`EGL_DMA_BUF_PLANE0_OFFSET_EXT`/`EGL_DMA_BUF_PLANE0_PITCH_EXT` と（`EGL_EXT_image_dma_buf_import_modifiers` がある場合）`MODIFIER_LO/HI` を渡す。生成した `GL_TEXTURE_2D` に `LINEAR`・`CLAMP_TO_EDGE` を設定して `glEGLImageTargetTexture2DOES` で結び、`eglDestroyImageKHR` で EGLImage ハンドルだけを解放する（テクスチャ側が参照を保持する）。成功したら `r.surface_tex[w.id]` を差し替えて古いテクスチャを `gl.DeleteTextures` する。
  2. **CPU `mmap` フォールバック（`ts_surface_copy_dmabuf_pixels`）**: EGLImage が作れない／拡張が無い場合は、`offset` をページ単位で切り下げたオフセットから `mmap(..., PROT_READ, MAP_SHARED, ...)` でマッピングし、ページアラインの余り分（`delta`）を考慮して行コピーする（`buffer_scale` にも対応）。従来の SHM と同じ `render.upload_surface_texture` へ載せる。このフォールバックは LINEAR だからこそ可能である。
- **UV と `y_invert`**: dmabuf の `Y_INVERT` フラグ（bit 0）が立っているバッファは内容が y 反転して格納されているため、`Window_Item.tex_vflip` に記録し、純粋関数 `scene.tex_uv_rect(vflip)`（`src/scene/texture_uv.odin`）で UV の v 範囲 `(0,1)`／`(1,0)` を切り替える（2パス FBO 内描画・1パス直描き・Overview・layer の全 `draw_rect_tex` 呼び出しに共通適用）。SHM バッファに戻ったときは `tex_vflip = false` に戻す。
- **バッファ寿命の扱い**:
  - 設計書 §3.1 の鉄則「テクスチャとして GPU から参照している間は `wl_buffer.release` を送らない」に従う。
  - GPU 経路では `glEGLImageTargetTexture2DOES` 後もドライバによってはテクスチャが dmabuf 記憶域を直接参照するため、取り込み直後には release せず、**`sc->current_buffer` を次の commit が別バッファへ置き換わるまで（またはクライアントが破棄するまで、破棄リスナーが既に NULL 化する）保持する**。これにより、クライアントが `release` 直後に同じ dmabuf へ次フレームを描き込んで表示中テクスチャがティアリング／汚染されるのを防ぐ。SHM 経路も元々次の commit の `surface_release_current` まで保持しているので同じ規則に揃っている。
  - クライアント側の `frame` コールバックは M4 から導入している「1 フレーム提示後に `done` を返す延期方式」がそのまま適用される。

### 15.3 検証結果（M6）

- **事前プローブ**: WSLg 環境の surfaceless EGL（`EGL_PLATFORM_WAYLAND_KHR` で親ディスプレイから `wl_display` ベースの EGLDisplay を作成し `eglMakeCurrent(d, EGL_NO_SURFACE, ...)`）で `EGL_EXT_image_dma_buf_import`・同 `_modifiers` が有効であり、`memfd_create` で作った linear ARGB dmabuf を `EGL_LINUX_DMA_BUF_EXT` で取り込んで FBO 経由 `glReadPixels` で正しい色が読めることを確認済み。なお `/dev/dri/renderD128` は非特権ユーザーで `open` できないため、テストクライアントは `memfd_create` 上に dmabuf として読めるメモリを作って渡す方式を採用している（実 GPU ドライバの `gbm_bo_create` バッファではないため、実機 DRM ノード上での modifier 検証とは別枠とする）。
- **単体テスト（`odin test`）**: `src/wm`（15 件）・`src/config`（5 件）・`src/anim`（2 件）・`src/scene`（6 件、M6 の UV 反転テスト 2 件を追加）すべて PASS。
- **M6 統合セルフテスト**: `./build/tessera --m6-test --socket ts-m6test`（終了コード 0、`[self-test] PASS`）。
  - `tests/m6_dmabuf_client.c` を 5 モードで spawn する:
    - `event`: 非同期 `create` で `created` イベント経由の `wl_buffer` を作成し commit → `M6_CREATED_EVENT ok=1`・`M6_COMMITTED_OK`。
    - `immed`: `create_immed` で即時作成し commit → `M6_CREATED_IMMED`・`M6_COMMITTED_OK`。
    - `yinv`: `XRGB8888`＋`Y_INVERT` フラグ＋上下逆順のピクセルデータで作成・commit → テクスチャが `tex_vflip = true` になり、描画面では他の窓と同じ正立方向になること。
    - `failmod`: 非広告 modifier（lo=1）を指定して `create` → 非致命の `failed` イベントのみ受けて接続が死なないこと（`M6_FAILED_EVENT_OK non_fatal=1`）。
    - `badfmt`: 不正 fourcc `0x12345678` で `create` → `error 4`（`INVALID_FORMAT`、クライアント側 `err=71 = WL_DISPLAY_ERROR`）で拒否されること（`M6_BADFMT_REJECTED`）。
  - サーバー側で 3 つの dmabuf 窓（`event`・`immed`・`yinv`）が `tex_uploaded` になり、**`gpu_imports = 3`（GPU EGLImage 取り込み回数）、`mmap_imports = 0`** でゼロコピー経路だけで表示できたことをログで確認（`--m6-test` も `gpu_n >= 3` を PASS 条件に含めている）。
  - 保存した PPM（`/tmp/m6_1_dmabuf_effects.ppm`・`/tmp/m6_2_dmabuf_no_effects.ppm`・`/tmp/m6_3_dmabuf_overview.ppm`）を PNG に変換して目視確認し、3 窓すべてで「左半分赤・右半分青・上端の白バー・左上の緑四角」が正しい向きで描かれていること（`yinv` 窓も上下反転せず表示されていること）、Grid 配置・2パス FBO の角丸（`fx_draws=3`）、`fx_enabled=false` での 1 パス直描き（`fx=0, direct=3`）、Overview のズームアウトと非選択窓の減光がすべて機能していることを確認した。
- **回帰テスト（すべて PASS・終了コード 0）**:
  - `--self-test --spawn-foot`（M2）: PASS
  - `--m3-test --config /tmp/tessera-m3-test.toml`（M3a）: PASS
  - `--m3b-test`（M3b 擬似 IM）・`--m3b-test --fcitx`（実 fcitx5+mozc）: 両方 PASS
  - `--m5-test`（M5 2パス FBO・Overview・Grid・Layout_Edit）: PASS

### 15.4 M6 の制約・残課題

- **広告する修飾子は `LINEAR` のみ**: タイル化・圧縮 modifier（AMD／Intel の最適化レイアウト）を広告しないため、対応する Mesa クライアントが LINEAR バッファで描画する（パフォーマンス上の最適化が入っていない可能性がある）。実機 AMD/Intel での最適 modifier 対応と `wp_linux_dmabuf_feedback_v1`（v4）は今後の課題。
- **対応フォーマットは単一プレーンの `ARGB8888`・`XRGB8888` のみ**: YUV（NV12 等のビデオ用マルチプレーン）や RGB565・10bit は未対応。`INTERLACED`／`BOTTOM_FIRST` フラグは拒否する。
- **`wl_drm` は未実装**: `zwp_linux_dmabuf_v1` のみの公開。`wl_drm` しか使わない古いクライアントは dmabuf を使えない。
- **実機 TTY／実 DRM GPU 上のクライアント検証は未実施**: WSLg（llvmpipe）上の検証であり、KMS スキャンアウト用 dmabuf・実 GPU の GBM バッファ取り込みは実機 TTY 環境で確認する必要がある（§13.5 の TTY 残課題とセット）。
- **CPU `mmap` フォールバック経路の自動テストは未実行**: WSLg では常に GPU（EGLImage）経路が成功したため、`mmap` 経路はコード上の実装確認にとどまる。将来 `--disable-dmabuf-import` のようなデバッグフラグを用意すると強制検証しやすい。
## 16. M7 実装の設計記録（サーバーサイドカーソル・`xdg_activation_v1`・セッション整備）

### 16.1 サーバーサイドカーソル（`c_shim/cursor_shim.c` / `src/scene/cursor_arrow.odin`）

- **背景**: M6 までの `ptr_handle_set_cursor` は、渡されたサーフェスを `role = 3`（subsurface）に書き換えるだけで、カーソルとしての描画・hotspot オフセット・`NULL` 指定時の既定カーソルが一切実装されていなかった。Toplevel サーフェスを誤って `set_cursor` に渡しても拒否されず、タイルツリーが壊れる可能性があった。
- **カーソルロール `TS_ROLE_CURSOR = 6`**（`shim_internal.h`）:
  - `ts_cursor_handle_set_cursor` は `set_cursor` を受けると、まず `ksc->server`（`wl_resource_get_user_data` 経由の `seat_client`）から `ts_server` を取得する（`server_shim.c` の `static g_active_server` は別ファイルから参照しない）。
  - `surface != NULL` の場合、`wl_resource_get_client` が呼び出し元 `wl_pointer` の client と一致するか確認し、異なれば `WL_DISPLAY_ERROR_INVALID_OBJECT` を送出する。
  - サーフェスの現在ロールが `0`（未ロール）または `TS_ROLE_CURSOR`（6）以外なら、サーフェスロールは一度決めると変更不可という Wayland の規約に従い、`sc->wl_res` に致命的プロトコルエラー（`WL_SURFACE_ERROR_INVALID_SIZE`＝role 違反に使用）を送る。`xdg_toplevel`（role 1）・popup（2）・subsurface（3）・layer（4）・IME popup（5）はすべて拒否される。
  - 合法な場合は `sc->role = TS_ROLE_CURSOR` とし、`sub_parent = NULL` にしてサブサーフェス経路から外す。`srv->cursor_surface_id`・`cursor_owner_client`・`cursor_hx`・`cursor_hy`・`cursor_set_total` を更新し、登録された変更コールバック（`ts_cursor_set_change_cb`）を呼んで Odin 側へ通知する。
- **commit とアイテム管理**:
  - `server_shim.c` の commit 処理で `sc->role == 5`（IME popup）に加え `TS_ROLE_CURSOR` も同一のプレーンサーフェス経路で処理し、`on_surface_committed(id, w, h, has_buffer)` を発火する。
  - Odin 側（`src/main.odin`）では `Window_Item.is_cursor` フラグを追加し、`on_cursor_change` と `on_surface_committed` のどちらで先に来てもカーソル面を識別できるようにする（`ts_surface_role == 6` も併用）。カーソル面は `record.state = .Created`・`record.mapped = false` とし、**タイルツリーにもヒットテストにも popup／layer 描画にも入れない**。`has_buffer` と `needs_upload` のみセットし、既存の SHM テクスチャアップロードループ（`upload_surface_texture`、ARGB8888 は premultiplied）で通常のテクスチャに載せる。
  - `on_surface_destroyed` で `Window_Item` 配列から除去する（`tree_remove` は未挿入 id では無害）。C 側でも `surface_on_destroy`・`ts_pointer_send_motion`（フォーカス変更時に `cursor_owner_client` と一致しないとき）・`ts_cursor_get_state` の各所で破棄済み／所有権外のカーソル id を 0 にクリアする。
- **描画位置とフォールバック矢印**:
  - `redraw_callback` の最後（IME 候補窓の後・`swap` 前）に `draw_software_cursor()` を呼び、最前面にソフトウェアカーソルを描く。`ts_cursor_get_state` が非 0 を返し、かつ対象 `Window_Item.tex_uploaded` が真なら `(ptr_last_x - hx, ptr_last_y - hy)` にそのテクスチャ（`cw.tex_w × cw.tex_h`）を描く。
  - カーソル未設定（`cursor_surface_id == 0`）、またはクライアントのテクスチャがまだアップロードされていない間は、内蔵の 24×24 矢印（`src/scene/cursor_arrow.odin` の純粋関数 `cursor_arrow_pixel(x, y)`）を `(ptr_last_x - 1, ptr_last_y - 1)`（hotspot `(1,1)`）に描く。
  - 矢印ピクセルは premultiplied `0xAARRGGBB`（白塗り `0xffffffff`・輪郭 `0xff151515`・透明 `0`）で生成し、`ensure_fallback_cursor_tex()` が初回に専用キー（既存 surface id と衝突しない `0xFFFF000000000001`）で `render.upload_surface_texture` へ一度だけ登録して使い回す（毎フレームの `glTexImage2D` を避ける）。`draw_rect_tex` には `premul = true`・vflip なしで渡す。
  - `ptr_last_x`・`ptr_last_y` は既存の `nested_on_ptr_motion`（nested／TTY 共通のポインタフック）で更新される。アクティブカーソルもフォールバックも、`ptr_last` を使うためポインタ移動に対してスプリング遅延なく即座に追従する。

### 16.2 `xdg_activation_v1`（`c_shim/activation_shim.c`）

- **XML とインターフェース名**: この環境の wayland-protocols staging XML（`xdg-activation-v1.xml`）を `protocols/` に vendored し、`THIRD_PARTY_NOTICES` に著作権表示（MIT、Aleix Pol Gonzalez / Carlos Garnacho）を追記した。本 XML の global インターフェース名は **`xdg_activation_v1`**（`z` 接頭辞なし）、トークンオブジェクト名は `xdg_activation_token_v1` であり、エラー enum は `XDG_ACTIVATION_TOKEN_V1_ERROR_ALREADY_USED` である。
- **トークン生成と保存**:
  - `get_activation_token` で `xdg_activation_token_v1` resource を作り、`user_data` に `Ts_Act_Token_State { srv, committed, ... }` を持たせる（`ts_server` への参照はここに持たせるため、グローバル変数に依存しない）。トークン resource の破棄デストラクタ `token_dtor` は user_data のみを解放する（トークン文字列のノードは解放しない）。
  - `commit` は二重 `commit`・`commit` 後の `set_serial`／`set_app_id`／`set_surface` をすべて `XDG_ACTIVATION_TOKEN_V1_ERROR_ALREADY_USED` で拒否する。
  - 初回 `commit` 時に `/dev/urandom` から 16 バイト（128 bit）を読み 32 文字の小文字 hex キーを生成する（`open` 失敗時のみ時刻ベース PRNG にフォールバック）。`srv->act_tokens` の先頭へ連結し、未消費トークンが `TS_ACT_MAX_TOKENS = 128` を超えたら最古のものを破棄してクライアントによる無制限メモリ消費を防ぐ。その後 `done(key)` を送信する。
  - 仕様上、トークン文字列は `done` 送信後にクライアントがトークンオブジェクトを `destroy` しても有効である必要があるため、ノードの寿命はトークン resource ではなくサーバーのリスト管理とする。
- **`activate` の検証とフォーカス昇格**:
  - `activate(token, surface)` では、まず `token_list_take` でリストから該当ノードを取り出して **一度限り消費（unlink＋free）する**。
  - 未知トークン・使用済みトークンはプロトコルエラーにせず `activation_ignored_total` を増やして無視する（DoS やフォーカス奪取を防ぐ）。
  - 有効なトークンであっても `surface` がサーバー管理下の有効なサーフェスでない、または呼び出し元 `wl_client` の所有サーフェスでない場合は `ignored_total` を増やして無視する（他 client の窓を勝手に前面化できないようにする）。
  - 成功時は `activation_accepted_total` を増やし、`on_surface_activate` コールバックを Odin に呼ぶ。Odin 側の `on_surface_activate_cb` は `w.is_toplevel && w.record.mapped` の場合のみ既存の `focus_window(id)` を呼ぶ（`app.focused_id` 更新・キーボードフォーカス送付 `ts_keyboard_set_focus`・枠線更新・configure 通知が一貫して走る）。

### 16.3 セッションスクリプトとインストール整備

- `assets/tessera-session`: 実行ファイル配置先の隣（または `PATH`）から `tessera` を探し、`XDG_SESSION_TYPE=wayland`・`XDG_SESSION_DESKTOP=tessera`・`XDG_CURRENT_DESKTOP=tessera`・`MOZ_ENABLE_WAYLAND=1`・`QT_QPA_PLATFORM=wayland` などを設定して `exec tessera --backend tty "$@"` を実行する bash ラッパー。
- `scripts/install.sh`: `./build.sh` で生成した `build/tessera`（または `--build` 指定で先にビルド）と `assets/tessera-session` を `$DESTDIR$PREFIX/bin/`（初期値 `/usr/local/bin`）へ `install -Dm755` で配置し、`assets/tessera.desktop` の `Exec=` 行を `Exec=$PREFIX/bin/tessera-session` に書き換えて `$DESTDIR$SESSION_DATADIR/wayland-sessions/tessera.desktop`（初期値 `/usr/share`）へ 0644 で配置する。`PREFIX`・`DESTDIR`・`SESSION_DATADIR` でパッケージング用の差し替えが可能。
- `.gitattributes` に `*.xml text eol=lf` と `tessera-session text eol=lf` を追加し、Windows 上の Git 経由で checkout しても XML・セッションスクリプトの改行コードが壊れないようにした。

### 16.4 検証結果（M7）

- **単体テスト（`odin test`）**: `src/wm`（15 件）・`src/config`（5 件）・`src/anim`（2 件）・`src/scene`（8 件、M7 のフォールバック矢印形状テスト 2 件を追加）すべて PASS（計 30 件）。
- **M7 統合セルフテスト**: `./build/tessera --m7-test --socket ts-m7test`（終了コード 0、`[self-test] PASS`）。`tests/m7_client.c` を 3 モードで spawn し、約 100ms 周期のタイマーで状態遷移する。
  - **カーソル表示と hotspot**: `cursor` モードの 400×300 窓（`m7-cursor`）の内部 `(140,140)` へ `nested_on_ptr_motion` で合成移動を送って `wl_pointer.enter` を発生させる。クライアントは 32×32 マゼンタ（`0xffff00ff`）のカーソル面（ローカル `x=16..19, y=8..11` のみシアン `0xff00ffff`）を作り、`set_cursor(..., hx=16, hy=8)` を送る。サーバー側で `cid != 0`・`hx=16`・`hy=8`・`ts_surface_role == 6`・テクスチャ 32×32 が確認でき、保存した `/tmp/m7_1_client_cursor.ppm` のスクリーン座標 `(140,140)` がシアン `(0,255,255)`・`(130,136)`（カーソル左端のマゼンタ部分）が `(255,0,255)` であることを読み取って検証した。PNG 化した目視確認でも正位置にカーソル面が載っていることを確認した。
  - **role 変更拒否**: `roleerr` モードが `xdg_toplevel` 化・マッピング済みの 320×200 サーフェスに対して `set_cursor` を送り、プロトコルエラー（`wl_display_get_error != 0`）が発生することをクライアント側で確認（ログ `M7_ROLEERR_REJECTED`）。サーバーは落ちずテストを継続する。
  - **NULL カーソルとフォールバック矢印**: クライアントが 5.5 秒後に `set_cursor(..., NULL, 0, 0)` を送ると `cursor_surface_id` が 0 に戻り、`cursor_set_count` が 2 回以上になる。保存した `/tmp/m7_2_fallback_cursor.ppm` で矢印の内部白塗り（`(ptr_x+1, ptr_y+4)` → `(255,255,255)`）と先端の黒輪郭（`(ptr_x, ptr_y)` → `(21,21,21)`）をピクセル検証し、PNG 目視でも白矢印へ切り替わっていることを確認した。
  - **activation**: `act` モードの 2 つの toplevel（360×260、`m7-act-1`／`m7-act-2`）に対し、1 番目のサーフェス情報でトークンを取得 → token object を `destroy` → `activate(token, s2)` を実行。`s2` が `wl_keyboard.enter` を受けること（`M7_ACT_S2_FOCUSED`）と、同じトークンの再利用・未知トークンがともに無視されてフォーカスが `s2` に留まること（`M7_ACT_REUSE_IGNORED`・`M7_ACT_UNKNOWN_IGNORED`）をクライアントログで確認。サーバー側カウンタも `issued=1, accepted=1, ignored=2` かつ `app.focused_id` が act 窓（2 番目の窓）を指していることを検証して PASS した。
- **インストーラ検証**: `bash -n`（構文チェック）に加え、`DESTDIR=/tmp/m7-install-stage PREFIX=/usr/local ./scripts/install.sh` で一時ディレクトリへ展開し、3 ファイルのパス・パーミッション・`tessera.desktop` の `Exec=/usr/local/bin/tessera-session` を確認した。
- **回帰テスト（すべて PASS・終了コード 0）**: `--self-test --spawn-foot`（M2）・`--m3-test --config /tmp/tessera-m3-test.toml`（M3a）・`--m3b-test`（M3b 擬似 IM）・`--m3b-test --fcitx`（実 fcitx5+mozc）・`--m5-test`（M5）・`--m6-test`（M6 dmabuf）・`--m7-test`（M7）の 7 本すべて成功。

### 16.5 M7 の制約・残課題

- **ソフトウェアカーソルのみ**: KMS ハードウェアカーソルプレーンは使わず、GPU フレームバッファへのオーバーレイ描画のみ（描画遅延は 1 フレーム分、フレームレートに依存）。`buffer_scale` 2 以上や fractional scale のカーソルテクスチャには未対応（論理ピクセル 1:1 描画）。
- **ポインタ入替時のカーソル**: ポインタが別 client の窓へ移った瞬間、その client がまだ `set_cursor` を呼んでいない間はフォールバック矢印が表示される（仕様通りの挙動だが、WM 側カーソル形状の使い分けは今後の課題）。
- **activation トークンの有効期限・詳細照合**: トークンに時間ベースの失効期限がない（上限 128 件のリングで古いものから破棄）。`set_serial`・`set_surface`・`set_app_id` は記録のみで、`activate` 時には「有効なトークンを知っているか」「ターゲット surface が呼び出し元 client のものか」のみを検証する。
- **TTY 実機での公開セッション検証は未実施**: `tessera-session` と `install.sh` は配置検証までであり、実機ディスプレイマネージャーからの起動・KMS 表示・`Ctrl+Alt+F*` VT 切替は実機 TTY 検証課題（§13.5）に含まれる。

---

## 17. M8 実装の設計記録（`ext_session_lock_v1`・ドラッグ＆ドロップ・公開貢献規程）

### 17.1 `ext_session_lock_v1` v1 の設計とセキュリティ不変条件

- **プロトコル同梱と生成**: `wayland-protocols` の `staging/ext-session-lock/ext-session-lock-v1.xml` を `protocols/ext-session-lock-v1.xml` にコピー（UTF-8 BOM 無し・LF、MIT・Copyright (C) 2021 Isaac Freund を `THIRD_PARTY_NOTICES` に記載）。インターフェース名に `z` 接頭辞は無く、マネージャー global 名は `ext_session_lock_manager_v1`、バージョン 1 で固定。`build.sh` が server/client ヘッダーと `ext-session-lock-protocol.c` を生成し、`session_lock_shim.c` を C シムにリンクする。
- **ロック状態機械（`ts_server`）**:
  - `session_lock_latched`（0/1）が「論理的にセッションがロック状態か」を示すフラグで、Odin 描画側は `ts_session_lock_is_locked` とコールバック（`on_lock_change_cb`）で即座に参照する。`session_lock_state` は内部状態（0=非ロック、1=ロック要求受領〜最初のロックフレーム提示前、2=`locked` 送信済み確定ロック）を表す。
  - `lock()` リクエストを受けた瞬間に `session_lock_latched = 1`・`state = 1` にし、`active_lock_res` を登録、`ts_dnd_cancel_for_lock` で進行中のドラッグ＆ドロップを必ずキャンセルし、`ts_keyboard_set_focus(s, 0)` で通常窓のキーボードフォーカスを外す。**この時点ですでに画面には通常窓を一切描画しない**（§17.2 のロック専用描画パス）。
  - `locked` イベントはロック直後に即送らず、合成器が最初のフレームを提示した直後（`ts_server_complete_frame_callbacks` 内から `ts_session_lock_after_present` を呼ぶ）に送り、`state = 2`・`session_lock_ever_sent = 1` にする。これにより、まだロック画面が準備できていないのにアンロック扱いになる瞬間や、ロック画面未提示のまま `locked` だけが飛ぶ不整合を防ぐ。
  - 既に別クライアントがロックを所有している最中に別クライアントが `lock()` した場合は、既存ロックには干渉せず新しい `ext_session_lock_v1` オブジェクトへ `finished` だけを送って拒否する。
- **ロック解除・破棄の厳密な制約**:
  - `locked` 送信後（`session_lock_ever_sent`）に `destroy` リクエストが来た場合は `EXT_SESSION_LOCK_V1_ERROR_INVALID_DESTROY` を post する。
  - `locked` 送信前に `unlock_and_destroy` された場合は `EXT_SESSION_LOCK_V1_ERROR_INVALID_UNLOCK` を post する。
  - `unlock_and_destroy` が正常に受理された場合のみ、**`wl_resource_destroy` を呼ぶ前に** `session_lock_latched`・`state`・`ever_sent`・`active_lock_res` をすべてクリアしてから `wl_resource_destroy` を実行する（破棄デストラクタ `lock_res_dtor` 内で再入判定が走っても誤ってロック維持しないため）。完了カウンタ `session_lock_completed_total` を加算し、通知コールバックで Odin に解除を伝える。
  - **クライアント死亡時の扱い**: `lock_res_dtor` で `active_lock_res == r` を確認し、既に `locked` を送っていた場合は**ロックを解除せず** `state = 2` を維持する（ロック面が残っていればそれを描画し、なければ黒色のフォールバックを描画し続ける）。その後 `active_lock_res == NULL` になった状態で新たな `lock()` が呼ばれれば takeover として受け付けられる。一方、`locked` を送る前のクライアント死亡・プロトコルエラー切断（`lockcommit`・`locknull` のエラー検証含む）は未確定ロックのキャンセルとみなして `session_lock_latched = 0` に戻す。
- **ロックサーフェス（`ext_session_lock_surface_v1`、role = `TS_ROLE_LOCK` = 7）**:
  - `get_lock_surface(id, surface, output)` の検証: `active_lock_res == r` かつラッチ中であること、`wl_surface` と `wl_output` の両方が呼び出し元クライアントのリソースであること、`sc->role == 0` かつ `xds == NULL` で `lock_ls_state` 未設定であること（違反は `EXT_SESSION_LOCK_V1_ERROR_ROLE`）、一度もバッファを attach/commit していないこと（`has_buffer || pending_buffer || current_buffer` が真なら `EXT_SESSION_LOCK_V1_ERROR_ALREADY_CONSTRUCTED`）、同一クライアント・同一 output に既存のロック面がないこと（`EXT_SESSION_LOCK_V1_ERROR_DUPLICATE_OUTPUT`）。合格すると `role = 7` を設定して `configure(serial, out_w, out_h)` を送る。仕様により、ロック成功・`locked` 送信まではロック面を表示せず内部コミット受付だけ行う。
  - `surface_handle_commit` で role 7 はプレーン `wl_surface` バッファ経路（role 5 IME・role 6 カーソルと同じ経路）に入る前に `ts_session_lock_on_surface_commit` を呼ぶ。検証は①初回 `ack_configure` 済みであること（未 ack なら `EXT_SESSION_LOCK_SURFACE_V1_ERROR_COMMIT_BEFORE_FIRST_ACK`）②非 NULL バッファが attach されていること（`EXT_SESSION_LOCK_SURFACE_V1_ERROR_NULL_BUFFER`）③バッファ論理サイズが output の `out_w × out_h` と一致すること（`EXT_SESSION_LOCK_SURFACE_V1_ERROR_DIMENSIONS_MISMATCH`）の 3 点。エラー時はバッファを昇格させず、フレームコールバックだけは必ずフラッシュしてクライアントの停止を防ぐ。`ack_configure` の serial は発行した `cfg_serial` と一致しなければ `INVALID_SERIAL` エラーとする。
  - 有効なロック面コミット後は `ts_session_lock_after_commit` がロック面へ `ts_keyboard_set_focus` を実行する。サーフェス破棄時は `ts_session_lock_on_surface_destroyed` で `lock_ls_state` を安全に解放し `sc` 参照を切る。

### 17.2 ロック中の描画・入力隔離と通常窓の復元（Odin 側）

- **`Window_Item` の追加フラグとタイルツリー非参加**: `is_lock`・`is_dnd_icon`・`App.session_locked`・`App.lock_focus_id`・`App.saved_focus_before_lock` を追加。`on_surface_committed` の先頭で `shim.ts_surface_role` が 7 または 8 の場合は `ensure_non_toplevel_item` でアイテムを確保して `is_lock`／`is_dnd_icon` を立て、`is_toplevel = false`・`record.mapped = false`・`record.state = .Created` にして `wm.tree_insert` や `apply_layout` を呼ばない（テクスチャのアップロードだけは `needs_upload` 経路で実行されるのでロック面のバッファは GPU に載る）。role 8 は描画専用で `is_dnd_icon` フラグと `ts_dnd_get_icon` で位置決めする。
- **ロック専用描画パス**: `redraw_callback` では `render.begin_frame` の直後にロック判定（`app.session_locked || ts_session_lock_is_locked`）を行い、真なら以下のみを実行して早期 return する。
  1. 全面を黒（`0,0,0,1`）で塗りつぶすフォールバック背景。
  2. `is_lock` かつ `tex_uploaded` なアイテムだけを `(0, 0, out_w, out_h)` にテクスチャ描画。
  3. スクリーンショット要求があれば保存し、swap → `ts_server_complete_frame_callbacks` → `ts_server_flush_clients` を実行（`complete_frame_callbacks` 内で `ts_session_lock_after_present` も走る）。
  - 通常の toplevel・layer-shell（bottom/top/overlay とも）・popup・サブサーフェス・IME 候補窓・DND アイコン・`draw_software_cursor()`（クライアントカーソル・内蔵フォールバック矢印とも）を一切呼ばないため、ロック面が未コミットの間もクライアント死亡直後も情報漏れなく黒画面になる。
- **ロック中の入力ルーティング**:
  - `focus_window` はロック中に role 7 以外の `id` を拒否する。`nested_on_key` は WM バインディング（`Alt+Q`・`Alt+V` 等）・IME 変換・モード遷移をすべて迂回して `shim.ts_keyboard_send_key_direct` で現在の `kb_focus_id`（ロック面）へ直接 `wl_keyboard.key` を送る（Ctrl+Alt+Q の非常停止のみ残す）。`nested_on_mods` も修飾キー状態をロック面へそのまま送る。
  - ポインタは `nested_on_ptr_motion` でロック面 ID（`find_lock_surface_id`、優先的に `tex_uploaded` な面）へ全面 `(0,0)` 基準で motion を送り、`nested_on_ptr_button` も通常窓の `focus_window`・popup dismiss をスキップしてボタンを送る。`nested_on_ptr_axis` はロック中は無視する。
  - `on_surface_destroyed` はロック中に破棄対象を除去したあと `wm.tree_remove` や通常窓へのフォーカス再割当・`apply_layout` を行わず、別のロック面が残っていればそこへフォーカスを移して redraw する。
- **ロック解除後の復元**: `on_lock_change_cb(locked=0)` で `session_locked` を解除し、ロック前に退避した `saved_focus_before_lock` の窓がまだマップ済みなら `focus_window` でキーボードフォーカスとアクティブ枠を戻す。ロック面が後から `wl_surface.destroy` された場合も通常の破棄経路に乗る（タイルツリーには入っていないため `tree_remove` は無害）。

### 17.3 `wl_data_device` ドラッグ＆ドロップ（DND）

- **実装場所と C／Odin の分担**: プロトコル検証・リソース生成破棄・action 交渉・`enter`/`leave`/`motion`/`drop` 送信は `c_shim/data_shim.c` に実装し、`ts_pointer_send_motion` / `ts_pointer_send_button`（`server_shim.c`）から `ts_data_device_on_pointer_motion` / `ts_data_device_on_pointer_button` へフックする。Odin はアイコンのテクスチャ管理・最前面描画（通常窓・ポップアップの上、ソフトウェアカーソルの下）・テストオーケストレーション・純粋交渉ロジックの単体テストを担う。直近のボタン押下 serial は `ts_pointer_send_button` が `wl_display_next_serial` した値を `s->last_button_serial` に保存する。
- **`start_drag` の検証とエラー**:
  - セッションロック中（`session_lock_latched`）は DND を開始しない（ログのみで無視）。
  - `origin` が NULL または送信元クライアントの surface でない場合は `WL_DISPLAY_ERROR_INVALID_OBJECT` を post する。
  - `source` が非 NULL なら、同一クライアント・プライマリセレクションではないこと・alive であることを確認し、**`ds->used` が 1 なら `WL_DATA_DEVICE_ERROR_USED_SOURCE` を post する**（1 回使った source の再使用禁止を厳密化）。これに合わせて既存の `set_selection` にも `src->used` チェックと `src->used = 1` を追加し、`set_selection` と `start_drag` のどちらで先に使われた source も再利用不可とした（`dndused` モードが検証）。
  - `icon` が非 NULL なら同一クライアントの surface であることと `sc->role == 0` を検証し、既に別ロール（xdg_toplevel 等）が付いていれば `WL_DATA_DEVICE_ERROR_ROLE` を post する（`dndbad` モードが検証）。合格した icon surface には `TS_ROLE_DND_ICON = 8` を設定し `sub_parent` を外す。
  - `start_drag` 開始時に進行中の DND があれば既存ドラッグをキャンセルしてから新しいドラッグ状態（`dnd_active=1`・`dnd_source`・`dnd_origin_id`・`dnd_icon_id`・`dnd_source_actions`）を初期化する。
- **ポインタ追従と対象 surface 遷移**:
  - `ts_data_device_on_pointer_motion` は `dnd_active` 中のみ働く。まず DND 対象候補を絞り込む：icon・カーソル面を除外し、ドラッグ元 `source` がある場合は**別クライアントの surface のみ**を対象とする（自クライアント内のオリジン面には DND を進入させない。source が NULL の `start_drag` のみ自クライアントを許可）。
  - 対象面が切り替わるときは、以前の対象面に `leave` を送り以前の `offer` リソースをサーバー側で破棄してから、新しい対象面のクライアントが持つ非 primary の `wl_data_device` を探して `offer_create` で `wl_data_offer` を作る。
  - **イベント送信順序の修正**: 最初の実装では `wl_data_device_send_enter` を MIME `offer` イベントより先に呼んでいたため、クライアント側で `enter` のハンドラが先に走り `offer` オブジェクトを正しく識別できず MIME 文字列（`offer` イベント）が後から届いて `enter` 内で確認できない不具合があった。Wayland 仕様どおり **`data_offer` → 各 MIME の `offer` → `source_actions`（offer version ≥ 3）→ `enter`** の順に送信するよう修正し、クライアントは `enter` 内で即座に `accept` と `set_actions` を呼べるようになった。同じ対象面内の移動では `wl_data_device_send_motion` を送る。
- **DND アイコンの表示**: `wl_surface.offset(dx, dy)`（従来 `surface_handle_offset` は no-op だった）で `icon_dx`・`icon_dy` を保存するようにし、`ts_dnd_get_icon` が `ptr_last_screen_x/y + icon_dx/dy` を返す。Odin の `redraw_callback` では DND アクティブ時に icon surface のテクスチャをその座標へ（`is_dnd_icon` なのでタイルツリーや通常窓のヒットテストには入らず）64×64 等のサイズで描く。
- **drop・finish・cancel の遷移**:
  - ドラッグ中のボタンイベントは通常の `wl_pointer` 経路へは流さず DND ハンドラで消費する。左ボタン（`0x110`）の release で `dnd_perform_drop` を実行する。
  - ターゲット surface に `enter` 済みのとき: `s->dnd_dropped = 1`・`dnd_drop_total++` とし、ソースへ `wl_data_source_send_dnd_drop_performed`（v3+）・ターゲットへ `wl_data_device_send_drop` を送る。その後ターゲットが `wl_data_offer.finish` を呼ぶと（または drop 後に offer が破棄されると）、`dnd_complete_success` がソースへ `action` と `dnd_finished` を送ってドラッグ状態をクリーンアップし `dnd_completed_total++` する。
  - ターゲット外でのボタン解放、ドラッグ中の別ボタン押下、`offer.finish` を伴わないキャンセル、ソース破棄、オリジン面破棄、またはセッションロック開始は `dnd_cancel_internal` へ入り、`dnd_active` 等の内部フィールドを先にクリアしてから（再入安全のため）ターゲットへ `leave`・`offer` 破棄・ソースへ `cancelled`（`notify_source` 時）を送り `dnd_cancelled_total` を加算する。`dnd_target_dev` が破棄された場合も `device_on_destroy` でターゲット参照と `dnd_offer` をクリアする。
  - 不正な `offer.finish`（`dnd_dropped` 前の呼び出し）は `WL_DATA_OFFER_ERROR_INVALID_FINISH` を post する。`wl_data_source.set_actions` と `wl_data_offer.set_actions` は `COPY|MOVE|ASK` 以外のビットを含むマスクを `INVALID_ACTION_MASK`、不正な preferred action 値を `INVALID_ACTION` として拒否する。`offer.accept` で `mime_type` が NULL の場合にソースへ `target` イベントを送らないようガードも追加した。
  - **action ネゴシエーションの純粋ロジック**: C 側 `dnd_negotiate_action` と同じ規則を `src/scene/lock_dnd_policy.odin` の `dnd_negotiate_action_pure` に実装し、`set_actions` で target から preferred と action mask を受け取ったら `dnd_action = dnd_negotiate_action(source_actions, offer_actions, preferred)` を計算してソース・オファー双方へ v3 の `action` イベントを送る。規則は「preferred が `avail = source & target` に含まれるなら preferred → なければ `COPY` → `MOVE` → `ASK` の優先順位で `avail` から 1 つ選択 → どれも無ければ `NONE`」。

### 17.4 公開用 `CONTRIBUTING.md` の内容

- 公開リポジトリ（<https://github.com/Keychrom/tessera>）向けにリポジトリルートへ英語の `CONTRIBUTING.md` を新規作成した（UTF-8・LF・BOM 無し）。主な内容:
  - **プロジェクト原則**: `wlroots`／Smithay 不使用、C シムはプロトコル処理・Odin はポリシー、surface ロール不変、拒否コミット時もフレームコールバックを必ず流す、全リソースに破棄リスナーを付ける、セッションロックのセキュリティ境界、実機 TTY 未検証の正直な記載。
  - **リポジトリ構成・依存関係とビルド手順**、nested・`--socket` 指定での実行方法。
  - **テスト要件**: 4 パッケージの `odin test`、全マイルストーンセルフテスト（`--self-test`・`--m3-test`・`--m3b-test`（`--fcitx` 含む）・`--m5-test`・`--m6-test`・`--m7-test`・`--m8-test`）のコマンド、専用ソケット名の使用・旧プロセス掃除・PPM の目視確認・テスト基準を緩めないこと、`install.sh` の `DESTDIR` ステージングと `bash -n`・実行権限（`100755`）確認手順。
  - **コーディングスタイル**: LF・UTF-8（BOM 無し）、C の `ts_` 接頭辞と `static`、Odin の `snake_case`、公開ヘッダー（`server_shim.h`＋`src/shim/server.odin`）と内部ヘッダー（`shim_internal.h`）の使い分け、ログ接頭辞、コミット件名規約。
  - **新規 Wayland プロトコル追加の 8 ステップ手順**（XML 同梱と `THIRD_PARTY_NOTICES`・`build.sh` scanner/リンク・shim の global bind と role/リソース検証・`server_shim.c` の commit/destroy 統合・Odin FFI とタイルツリー非参加・描画とポインタ振り分けと純粋単体テスト・`tests/mX_client.c` と `--mX-test`・`DESIGN.md`／`README.md` 更新）と **PR チェックリスト**。

### 17.5 M8 の検証結果

- **単体テスト（すべて rc=0・PASS）**: `src/wm`（15 件）・`src/config`（5 件）・`src/anim`（2 件）・`src/scene`（10 件、M8 で追加した `lock_dnd_policy_test.odin` の action 交渉・ロック描画／フォーカス判定 2 件を含む）の合計 **32 件**がすべて成功。
- **M8 統合テスト（`--m8-test`、終了コード 0・`[self-test] PASS`）**:
  - **DND エラー拒否**: `dndbad` が `ROLE` エラー（`WL_DATA_DEVICE_ERROR_ROLE`）を、`dndused` が `USED_SOURCE` エラー（`WL_DATA_DEVICE_ERROR_USED_SOURCE`）を受けて切断され、残る通常マップ窓が `dndsrc`（400×300）と `dnddst`（360×280）の **2 枚のみ**であることを確認。2 窓の論理配置（テスト内でスプリングを収束させた後のスクリーン矩形）はリランごとにスタック順が入れ替わり得るが、実行時の `window_screen_rect` から中心座標を取得するためどちらの並びでも安定して動作する。
  - **DND ドラッグ・アイコン・ドロップ完了**: `dndsrc` 窓中心の左ボタン押下で `start_drag`（アイコン `role=8`、サイズ 64×64）が始まり、ターゲット中心へポインタ移動すると `[dnd] enter target` とともに `dst` ログで `M8_DND_ENTER`・`mime_ok=1` を確認。保存した `/tmp/m8_1_dnd_drag.ppm` ではターゲット上の icon 位置（テストでは `dst_x+42, dst_y+42`＝アイコン内部右下余白）のピクセルがシアン系 `(0,229,255)` であることを確認し、PNG 化して赤窓・緑窓とカーソル直下のシアン四角を目視確認した。左ボタン release で `drop` → `offer.finish` → `dnd_finished` が通り、`dnd_active=0`・`dnd_completed_count=1`・`dnd_drop_count=1`・ソースログ `M8_DND_FINISHED`・宛先ログ `M8_DND_DROP` を満たした。
  - **セッションロック表示と完全遮断**: `lock` クライアントが `M8_LOCKED_EVENT` と `M8_LOCK_SURFACE_MAPPED`（`out_w × out_h`）を出力し、ロックサーフェス（role 7）のテクスチャがアップロードされることを確認。`/tmp/m8_2_lock_screen.ppm` で `(20,20)`＝`(16,64,224)`（青）、`(230,230)`＝`(0,255,64)`（緑パッチ）、通常窓の位置（例 `(368,40)` または `(1012,40)`）＝`(16,64,224)` となり、通常窓・カーソルが一切描かれていないことをピクセル確認。PNG でも全面青＋緑パッチのみであることを目視確認した。
  - **ロック面キー入力による解除と通常窓復元**: ロック面へ `KEY_SPACE`（`key=57`）を送るとロッククライアントの `kb_key` が `M8_LOCK_KEY_RECEIVED` → `unlock_and_destroy` を実行して `M8_UNLOCK_SENT` を出力し、サーバー側で `session_lock_completed_total` が `1`・`ts_session_lock_is_locked=0` になった。ロック面を破棄して通常窓の描画に戻った後の `/tmp/m8_3_after_unlock.ppm` で `dndsrc` 窓中心（マップ直後の赤 `0xffd02828` により `(208,40,40)`）が復帰していることをピクセルと PNG 目視の両方で確認した。
  - **ロック系プロトコルエラー拒否**: 最後に起動した `lockcommit`（初回 `ack_configure` 前 commit）と `locknull`（`ack_configure` 後にバッファを attach せず commit）がそれぞれプロトコルエラー（`commit_before_first_ack`・`null_buffer`）で切断され、未確定ロックが `lock_res_dtor` によって安全にキャンセルされて通常画面に戻ることをログで確認した。
- **回帰テスト（8 本すべて PASS・終了コード 0）**: 新規 `--m8-test` に加え、既存の `--m7-test`・`--self-test --spawn-foot`・`--m3-test --config /tmp/tessera-m3-test.toml`・`--m3b-test`・`--m3b-test --fcitx`（実 fcitx5+mozc）・`--m5-test`・`--m6-test` がすべて PASS。`bash -n scripts/install.sh assets/tessera-session` と `DESTDIR` ステージング（`Exec=/usr/local/bin/tessera-session`）も確認済み。

### 17.6 M8 の制約・残課題

- **単一出力前提のロック**: `configure` は現在の `s->out_w × s->out_h` を使い、ロック中の出力ホットプラグ（新規 `wl_output` の追加・解像度変更に追随する `configure` の再送や複数出力分の `get_lock_surface` 管理）は行わない。物理マルチモニター環境で使う場合は出力ごとのロック面管理と `wl_output` リスナーの拡張が必要。
- **ロック中の入力経路の制約**: ロック面のキーボード・ポインタは libwayland-server の通常 seat リソース経由で送っている。ロック面が破棄された後の空間クリックや `surface_destroy` 後のフォーカス再取得（同じクライアントが新しいロック面を作り直す場合の追跡）は最小限のフォールバックのみで、物理 TTY（libinput 経由のフルキー入力）でのロック画面検証は未実施である。
- **DND のデータ転送・MIME 処理の深い検証は未実施**: 本マイルストーンでは `enter`・`accept`・`set_actions`・`motion`・`leave`・`drop`・`offer.finish`・`dnd_finished`・`cancelled` のプロトコル遷移と icon 描画を検証しており、ターゲットが `wl_data_offer.receive(mime, fd)` で要求した実データ（テキスト本文）のパイプ経由の読み書き・ソース側 `send` ハンドラの実装完了確認まではセルフテストに含めていない（`data_shim.c` の `offer_receive` は既存のソース送信手続きに委譲する）。`wl_data_device.start_drag` に渡される `serial` の厳密な直近イベント照合（`wl_display_get_serial` ベースの有効期限検査）も未実装で、権威ある serial がない場合の扱いは今後の課題。
- **DND のタッチ・キーボード起因のドラッグ、ドラッグ中のポインタカーソル形状の指定**: マウス（左ボタン）ベースの DND のみを想定しており、タッチによるドラッグ（`wl_touch`）や `wl_data_offer` の preferred action が `ASK` のときのモーダル選択 UI は未実装。DND 中は通常のポインタカーソル画像のクライアント更新を抑制してコンポジターのカーソルとアイコンだけを表示している。
- **実機 TTY でのロック・DND**: WSLg（nested バックエンド＋ソフトウェア GL）での検証のみ実施しており、実機 DRM/KMS・libinput 環境での画面ロックと物理キーボードによる解除は実機検証課題に残る。

## 18. M9 実装の設計記録（`wp_presentation-time`・HiDPI／fractional-scale・`xdg-shell` 状態とサイズ制約）

### 18.1 `wp_presentation`（presentation-time v2）

- **プロトコル定義**: `protocols/presentation-time.xml`（Collabora, MIT）を同梱し、`wayland-scanner` で server-header / private-code / client-header を生成する。公開 global はバージョン **2**（`ts_presentation_init`）。
- **バインドと `clock_id`**: クライアントが `wp_presentation` をバインドした直後に `wp_presentation_send_clock_id(r, CLOCK_MONOTONIC)` を送る。したがってクライアント側は `wl_registry_bind` 直後（`roundtrip` の前）にリスナーを登録する必要がある（テストクライアントの `reg_global` 内で登録している）。
- **`feedback` と surface ごとのキュー**: `feedback(surface, callback_id)` では `surface` がリクエスト元クライアント自身の `wl_surface` であり `ts_server_find_surface_by_wl` で解決できることを検証する。生成した `wp_presentation_feedback` リソースにはクライアントからのリクエストが 0 個のため `wl_resource_set_implementation(fr, NULL, fb, fb_dtor)` で実装し、サーフェスごとの `sc->present_fbs` リストへ挿入する。`present_fbs`・`present_inflight` は surface 作成時に `wl_list_init` で初期化する。
- **コミットと提示後の扱い**:
  - 通常の `wl_surface` および plain ロール（IME・カーソル・ロック・DND アイコン）の commit 経路で `ts_presentation_on_commit(sc, has_buf)` を呼ぶ。`has_buf == 0`（NULL バッファ・非表示コミット）の場合はその commit で表示される内容が存在しないため `present_fbs` と `present_inflight` の両方に対して `discarded` を送って破棄する。
  - 新しい非 NULL バッファのコミットが来たとき、`present_inflight` に残っている未提示フィードバックは次のフレーム提示に間に合わなかったものとみなして `discarded` を送る（陳腐化）。その後 `present_fbs` を `present_inflight` へ移す。`ts_xdg_on_surface_commit` が初期 configure 待ちとしてバッファを保留した commit では `ts_presentation_on_commit` を通さない。
  - `ts_server_complete_frame_callbacks`（スワップ完了後のフレーム完了処理、`ts_session_lock_after_present` の直後）から `ts_presentation_after_present` を呼ぶ。`CLOCK_MONOTONIC` の現在時刻を `clock_gettime` で取得し、`sec_hi/sec_lo`・`nsec`・`refresh_ns=16666666`・`s->present_seq` の 64 ビット連番・`WP_PRESENTATION_FEEDBACK_KIND_VSYNC` を付けて `presented` を送信し、`wl_resource_destroy` で破棄する（`fb_dtor` がリストからの unlink と `free(fb)` を担当）。
  - `sync_output`: `ts_server_send_presentation_sync_outputs(s, fb_res)` が `s->output_resources`（サーバーが公開する各 `wl_output`）を走査し、フィードバック対象リソースと同じ `wl_client` に属する出力リソースへ `wp_presentation_feedback_send_sync_output` を送る。サーフェス破棄時（`ts_presentation_on_surface_destroyed`）には保留・送信中の両リストを `discarded` で片付ける。

### 18.2 HiDPI（整数 `buffer_scale`）と `wp_fractional_scale_v1`

- **高解像度テクスチャ化（CPU 間引きの廃止）**: 従来 `ts_surface_copy_shm_pixels` は `current_scale > 1` のときに `scale` ピクセルごとに 1 ピクセルをサンプリングして論理サイズの小さなバッファを作っており、2x バッファの半分のテクセル情報（奇数行・奇数列）が失われていた。M9 では CPU 側で間引かず、`wl_shm_buffer` の全行・全幅（原寸 `w×h`）を `out_pixels` へコピーして `out_w=w, out_h=h` を返し、Odin 側はその原寸を GPU テクスチャ（`w.tex_w`・`w.tex_h`）にアップロードする。`ts_surface_copy_dmabuf_pixels` のフォールバック経路も同様に原寸コピーへ統一した。
  - 論理サイズは従来どおり `surface_handle_attach` で計算した `current_w/h`（整数 `buffer_scale > 1` のときは `w/scale, h/scale`、`scale` で割り切れない場合は `WL_SURFACE_ERROR_INVALID_SIZE`）を使うため、`on_surface_committed` が `w.record.width/height` に受け取る値は変わらない。
  - Odin の描画では `draw_toplevel_item` が表示矩形 `rc` と論理幅 `w.record.width` から `zoom_k` を求めてテクスチャ全体を矩形へマッピングする。これに合わせてサブサーフェス追従関数 `draw_subsurfaces_mapped` も `root.tex_w`（バッファ原寸）ではなく `root.record.width/height`（論理サイズ）と `sub.record.width/height` を基準にスケーリングするよう変更し、2x ルートの子サブサーフェス位置が 2 倍のズレになることを防いだ。
- **`wp_fractional_scale_v1`**:
  - `protocols/fractional-scale-v1.xml`（Copyright © 2022 Kenny Levinsen、MIT）を同梱。`ts_scale_init` で `wp_fractional_scale_manager_v1` v1 global を公開し、サーバー既定の `s->preferred_frac_120`（起動時 `120`、テストでは `ts_server_set_output_scale(s, 1, 180)` で `180` に設定）を `get_fractional_scale` 時に `wp_fractional_scale_v1_send_preferred_scale` で送る。
  - 検証: `surface` がバインド元 `wl_client` の所有であること、既に `sc->frac_scale_res` が存在しないこと（存在する場合は `WP_FRACTIONAL_SCALE_MANAGER_V1_ERROR_FRACTIONAL_SCALE_EXISTS` を post）を確認する。`wp_fractional_scale_v1` 自身の `destroy` と `wl_surface` 破棄の双方でリスナー・後始末関数 `ts_scale_on_surface_destroyed` が参照を解放し `use_fractional_scale` をクリアする。
  - **論理サイズ算出**: クライアントは fractional scale 使用時に `wl_surface.set_buffer_scale` を 1 のままにして `preferred_scale / 120` 倍の物理サイズのバッファを attach する仕様のため、`surface_handle_attach` では `scale <= 1` かつ `use_fractional_scale` が有効で `frac_scale_120 != 120` のとき、丸め式 `lw = round(w * 120 / frac_scale_120)`（四捨五入、1 以上かつ `TESSERA_MAX_SURFACE_DIM` 以下）で `pending_w/h` を計算する。整数 `buffer_scale > 1` が指定された場合は整数スケール側を優先する。

### 18.3 `xdg-shell` の最大化・フルスクリーンと min/max サイズ制約

- **min/max の double-buffer 化と検証**:
  - 従来 no-op だった `tl_set_min_size` / `tl_set_max_size` に実装を入れ、`xds->pending_min_w/h`・`pending_max_w/h` に保存する（0 はその次元の制約なしを表す）。
  - リクエスト時点で即座に検査し、負値または既存の pending 値と矛盾する組（`min != 0` かつ `min > pending_max`、あるいは `max != 0` かつ `max < pending_min`）があれば `wl_resource_post_error(r, XDG_TOPLEVEL_ERROR_INVALID_SIZE, ...)` を post する。
  - `wl_surface.commit` では `ts_xdg_on_surface_commit` の先頭で `apply_double_buffered_hints` を実行し、`pending_min/max` を `min_w/min_h/max_w/max_h` へ確定する。値が変わっていた場合のみ `ts_xdg_emit_state_cb` 経由で Odin の `on_xdg_state_cb` へ `(maximized, fullscreen, min_w, min_h, max_w, max_h)` を通知する（初期 configure 発行前の保留経路でも確定される）。
  - Odin 側では `Window_Item` に `min_w/h, max_w/h` を保持し、`set_spring_targets_for_all` でタイル（または最大化）目標サイズへ `scene.size_hints_clamp` を適用する。`min > max` や負値の拒否・double-buffer コミットの純粋モデルは `src/scene/presentation_scale_policy.odin` に実装し単体テストで網羅する。
- **最大化・フルスクリーンの状態遷移と `configure`**:
  - `xdg_toplevel` のリクエストハンドラは状態を書き換える際に相互排他にする：`set_maximized` は `maximized=1, fullscreen=0`、`set_fullscreen` は `fullscreen=1, maximized=0`（`output` 引数が NULL でない場合はクライアント所有かつ `wl_output` インターフェースであることを確認）、`unset_maximized` / `unset_fullscreen` は該当フラグのみクリアする。
  - 状態変更時は `notify_state_and_fallback_cfg` がまず Odin の状態コールバック `ts_xdg_emit_state_cb` を呼ぶ。Odin の `on_xdg_state_cb` はフラグ・サイズヒントを `Window_Item` に反映し、矩形や `configure` が必要になるよう `last_cfg_w/h` をリセットして `apply_layout()` を実行する。コールバック内で `ts_xdg_send_toplevel_configure` が送られなかった場合（例：未マップ窓）は C 側フォールバックが `out_w×out_h`（最大化・フルスクリーン時）または現在サイズ（解除時）で `configure` を送る。未マップ・マップ済みのいずれでもクライアントがサイズと states を受け取れるようにしている。
  - `ts_xdg_send_toplevel_configure` の states 配列を状態対応に変更：`fullscreen` なら `FULLSCREEN` のみ、`maximized` なら `MAXIMIZED` のみ、通常窓のみ `TILED_LEFT/RIGHT/TOP/BOTTOM` を積み、フォーカス時に `ACTIVATED` を追加する。従来 `MAXIMIZED` と `TILED_*` が混在しないよう配慮していたが、フルスクリーンで `TILED_*` を送っていた不整合を解消した。加えて未 ack `configure` の再送抑制条件に `state_mask` を含めることで、サイズが同じでも最大化／フルスクリーンへの状態変化時に `configure` が省略されないようにした。
  - **層別の描画順とヒットテスト**: `scene.toplevel_draw_tier` の優先度（通常非フォーカス=0、最大化非フォーカス=1、通常フォーカス=2、最大化フォーカス=3、フルスクリーン=4）に従い、通常・最大化窓を 4 パスで描き、`FULLSCREEN` 窓は `layer TOP`／`OVERLAY` のパネル層の後・ポップアップ層の前に全画面枠線なしで描く。フルスクリーン時はオープンフェードの縮小も無効にする。ポインタの `ptr_hit_test` でもポップアップの下・`TOP` パネルの上にフルスクリーン窓を置く。解除時（`unset_fullscreen`・`unset_maximized`）は `TILED_*` を含む states とタイル矩形での `configure` に戻る。

### 18.4 ビルド・著作権表記の変更

- `build.sh`：`presentation-time.xml`・`fractional-scale-v1.xml` の存在チェック、server-header / private-code / client-header の scanner 呼出し、`presentation_shim.c`・`scale_shim.c` と生成 protocol C の `libshim.a` 追加、`tests/m9_client.c` の `build/m9_client` ビルドブロック（`[2h/3]`）を追加。
- `THIRD_PARTY_NOTICES`：vendored な `protocols/presentation-time.xml`（Copyright © 2013-2014 Collabora, Ltd.、MIT）と `protocols/fractional-scale-v1.xml`（Copyright © 2022 Kenny Levinsen、MIT）の項目を追記した。

### 18.5 M9 の検証結果

- **単体テスト（4 パッケージすべて rc=0・PASS、計 37 件）**: `src/wm`（15 件）・`src/config`（5 件）・`src/anim`（2 件）・`src/scene`（15 件、既存 10 件＋ M9 の `presentation_scale_policy_test.odin` 5 件：時刻妥当性・120 分率丸め・min/max double-buffer と不正値拒否・クランプ・最大化／フルスクリーン遷移と描画優先度）がすべて成功。
- **M9 統合テスト（`./build/tessera --socket ts-m9 --m9-test`、終了コード 0・`[self-test] PASS`）**:
  - **presentation-time**: `clock_id=1`（`CLOCK_MONOTONIC`）を受信し、フィードバック 4 件に対して `presented=2`・`discarded=2`（置き換えられた未提示 commit と NULL バッファ commit が正しく破棄される）となり、`presented` の `nsec < 1e9`・`refresh_ns != 0`・`VSYNC` フラグ・`seq` の単調増加・`sync_output` が各々検証された。
  - **整数 HiDPI 2x**: `buffer_scale=2` で論理 `300×300`（テクスチャ `600×600`）の窓がマップされ、`/tmp/m9_1_hidpi_scale2.ppm` で 1 物理ピクセルの赤線（青背景中の赤系ピクセル検出＝CPU 間引きで消えないことの証明）・黄色マーカー・青背景の3点が一致した。PNG 化して左寄りの細い赤線と黄色四角がシャープに描かれていることを目視確認した。
  - **fractional scale 1.5x**: `preferred_scale=180` を受信し、物理 `600×450` バッファの論理サイズが `400×300` として計算されてテクスチャ `600×450` が読み込まれ、`/tmp/m9_2_fractional.ppm` で全面マゼンタ系 `(210,40,210)` をピクセルと PNG 目視の両方で確認した。`fracdup` は `wp_fractional_scale_manager_v1` のエラーコード 0（`fractional_scale_exists`）で切断された。
  - **min/max ヒント・最大化・フルスクリーン**: `min=400x300 max=1000x900` が `wl_surface.commit` で確定して Odin に通知され、`set_maximized` 後に `MAXIMIZED` state（`max=1 full=0 tiled=0`）で `max_w` ヒントによるクランプを反映した `1000×720` の矩形とシアン画素が `/tmp/m9_3_maximized.ppm` で得られた（右側 280px に背景が見え、PNG でも確認）。`set_fullscreen` 後は `FULLSCREEN` state（`max=0 full=1 tiled=0`）と `1280×720` 全面でピンク `(230,40,170)` が4隅を含めて一致し（`/tmp/m9_4_fullscreen.ppm`）、`unset_fullscreen` と `set_maximized` → `unset_maximized` で `TILED_*` 状態とフラグ解除が復帰した。`badsize` は `xdg_toplevel` のエラーコード 2（`invalid_size`）で切断された。
- **回帰テスト（8 本すべて PASS・終了コード 0）**: `--m8-test`・`--m7-test`・`--self-test --spawn-foot`・`--m3-test --config /tmp/tessera-m3-test.toml`・`--m3b-test`・`--m3b-test --fcitx`（実 fcitx5+mozc）・`--m5-test`・`--m6-test` がすべて PASS した。

### 18.6 M9 の制約・残課題

- **`presented` の時刻とリフレッシュ周期の近似**: `refresh_ns` は現状 `16666666`（60 Hz 固定、`wl_output` の `60000` mHz 広告に合わせた値）を返しており、`presented` の時刻も `clock_gettime(CLOCK_MONOTONIC)` のフレーム完了処理時刻である。nested（親 Wayland 表面のフレーム完了イベント）や物理 DRM page-flip の正確なハードウェア提示タイムスタンプ・リフレッシュ周期との同期、および `wp_presentation_feedback` に対する映像フレーム間隔の厳密計測は未実装。提示実績の確保のため、`ts_presentation_on_commit` では `has_buf` が真のバッファコミットのみを `present_inflight` へ移している。
- **スケールと出力の統合が手動 API 依存**: `ts_server_set_output_scale(s, output_scale_int, preferred_frac_120)` は C API として `wl_output` の `scale` イベント再送には対応するが、M9 の既定起動では `output_scale=1` のままであり、設定ファイル `[display]` 等からの自動配線やモニターごとの `preferred_frac_120` 切替（`wl_output` エンター／リーブ連動の per-output scale）は未実装。整数 `buffer_scale` と `fractional_scale` が同時に使われる非標準的な組合せでは整数 `buffer_scale` を優先する。
- **単一出力・DND / サイズヒントの残課題**: `set_fullscreen(output)` は `output` の所有権・インターフェース検証のみを行い、複数モニター間での指定出力切替は単一出力モデル上無視される。`set_min_size` / `set_max_size` はタイルと最大化の目標サイズにはクランプとして効くが、マウスによるインタラクティブリサイズ（`tl_resize`）へのエッジ移動量クランプ、`xdg_toplevel` の `set_minimized`（最小化状態のタスクバー管理）、WM ショートカットからの最大化／フルスクリーン切り替えバインドはまだ実装していない。
- **実機 TTY・実モニターでの HiDPI 検証**: 本マイルストーンの検証は WSLg nested（1280×720・ソフトウェア GLES3）で行っており、4K/Retina パネルや可変リフレッシュレート（VRR）環境の実機 DRM 出力における sharpness・負荷・表示品質は未測定である。

---

## 19. M10 実装の設計記録（`wp_viewporter`・`[display] scale`・最小化とインタラクティブリサイズ）

### 19.1 `wp_viewporter`（v1）と UV クロップ描画

- **プロトコル定義と C シム**: `protocols/viewporter.xml`（Copyright © 2016-2018 Collabora, Ltd. ほか、MIT）を同梱し、`c_shim/viewporter_shim.c` に `wp_viewporter` v1 global と `wp_viewport` オブジェクトを実装した。サーバー初期化チェーン（`ts_server_create`）で `ts_viewporter_init` を呼び、`wl_surface` 破棄時に `ts_viewporter_on_surface_destroyed` で `vp_ctx`・`destroy_listener`・`viewport_res` 参照を解放する。
- **`get_viewport` の検証**: 対象 `surface` がリクエスト元 `wl_client` の所有かつ有効なサーフェスかを検査し、他クライアントの surface や未知 ID には `wl_display` の `invalid_object` を post する。既に `sc->viewport_res` が存在する surface に再呼び出しされた場合は `WP_VIEWPORTER_ERROR_VIEWPORT_EXISTS`（コード 0）を post する。
- **リクエスト時検証（`set_source`・`set_destination`）**:
  - `set_source(x, y, width, height)` は `x/y/width/height` を 24.8 固定小数点（`wl_fixed_t` の 256 分率）として `vp_p_sx/sy/sw/sh` に保存する。`width <= 0 || height <= 0` または `x < 0 || y < 0`（値検証前に `wl_fixed_to_double` を使わず整数部・符号を判定）の場合は `WP_VIEWPORT_ERROR_BAD_VALUE`（コード 0）を post する。
  - `set_destination(width, height)` は `width <= 0 || height <= 0` で `WP_VIEWPORT_ERROR_BAD_VALUE` を post する。唯一の例外として仕様で定められた destination 解除のペア `width == -1 && height == -1` は `bad_value` にせず、両方とも `-1` にリセットして destination 未設定へ戻す（片方だけが負・0 の場合は拒否される）。
  - viewport オブジェクトの破棄（`wp_viewport.destroy`）では surface 側の `vp_p_*`／`vp_c_*` と `viewport_res` をすべてクリアし、次回 commit からクロップなしの描画に戻る（仕様どおり、クロップ状態は surface ではなく `wp_viewport` オブジェクトの lifetime に紐づく）。
- **commit 時の確定とサイズ算出（`ts_viewporter_on_commit`）**:
  - `surface_handle_commit` から従来の `buffer_scale` による `pending_w/h` 算出より先に `ts_viewporter_on_commit(sc)` を呼ぶ。`set_source` が設定されていて `set_destination` が未設定のとき、source サイズは整数でなければならないため `(sw & 0xff) != 0 || (sh & 0xff) != 0`（固定小数点の小数部が非ゼロ）なら `WP_VIEWPORT_ERROR_BAD_SIZE`（コード 1）を post して commit を拒否する。この検査はバッファ有無・NULL バッファ commit より先に行う。
  - 検証通過後、`vp_p_*` を `vp_c_*`（確定済み current 状態）へコピーし、コミット後に有効となるコンテンツ寸法 `(bw, bh)` を決定する。有効なバッファがない（NULL attach 後、または未表示）場合は `pending_w/h` を 0 にして通常の非表示処理へ戻す。
  - 整数 `buffer_scale` が 1 より大きいときは `base_w = bw/scale, base_h = bh/scale`（割り切れなければ `WL_SURFACE_ERROR_INVALID_SIZE`）を基準面とし、source 矩形の右下が `base_w*256`・`base_h*256` を超える（または `sx/sy < 0`）場合は `WP_VIEWPORT_ERROR_OUT_OF_BUFFER`（コード 2）を post する。
  - 論理サイズは `destination` があれば `(dst_w, dst_h)`、`destination` 未設定かつ `source` があれば `(sw/256, sh/256)`、どちらもなければ `(base_w, base_h)` とする。`1..TESSERA_MAX_SURFACE_DIM` 外なら `WL_SURFACE_ERROR_INVALID_SIZE` を post する。なお viewport を使わない fractional scale サーフェス（`use_fractional_scale` で `frac_scale_120 != 120`）の既存論理サイズ丸め `round(w*120/frac_scale_120)` は従来どおりフォールバックとして残す（プロトコル上の正準経路は `wp_viewporter` 併用である点を README に明記）。
  - surface 破棄後に `wp_viewport` の `set_source`／`set_destination` が呼ばれた場合は `vp_check_surface` が `WP_VIEWPORT_ERROR_NO_SURFACE`（コード 3）を post する（`ts_vp_ctx.surface_alive` フラグで判定し、surface 側の `sc` ポインタ参照が残っていてもダングリング参照しない）。
- **描画側の UV マッピング（`ts_surface_get_crop_uv` と `scene.crop_uv_rect`）**:
  - Odin の `uv_rect_of(w)` は `y_invert`（dmabuf の上下反転）を考慮した `tex_uv_rect` をベースに、`ts_surface_get_crop_uv` が返す正規化クロップ矩形 `[cu0,cv0,cu1,cv1]` を `scene.crop_uv_rect` に通してテクスチャ UV `[tu1,tv1,tu2,tv2]` に変換する。2 パス FBO 経路と 1 パス直接描画の両方でこの UV を使うため、2x 整数スケール・`Y_INVERT` 付き dmabuf・クロップの組合せでも座標がズレない。
  - UV 換算は `src` が基準面（`bw/scale`）のピクセル座標系であることに注意し、`u0 = (sx/256)*scale/bw` のように物理バッファ寸法で正規化する。

### 19.2 テクスチャアップロード後のバッファライフタイムと `base_buf_w/h`・`content_present`

- tessera は `wl_surface.commit` で SHM／dmabuf ピクセルを GPU テクスチャへコピー（または EGLImage として参照）した直後に `wl_buffer_send_release` を送り、`sc->current_buffer = NULL` にしてサーフェスの現在バッファ参照を手放す設計になっている（M6 以前からのリソース管理方針）。そのため Wayland の `wl_surface.current_buffer` 相当のポインタが commit 完了後に NULL になる点が、標準的なコンポジターの実装例と異なる。
- この設計のまま `current_buffer` を参照して viewport の `out_of_buffer` 判定や UV 計算を行うと、コミット直後のクロップが「バッファなし」と誤判定される。そこで `ts_surface_ctx` に `base_buf_w, base_buf_h`（直近コミットされた物理バッファのピクセル寸法）と `content_present`（非 NULL コンテンツが現在面にあるか）を追加し、`server_shim.c` の各ロールの commit 経路（role 5〜8 の plain surface 群と toplevel／xdg_popup 経路）で非 NULL attach 時に更新・NULL attach 時にクリアするようにした。
- `ts_viewporter_on_commit` の attach なし commit 時の再評価（`set_destination` だけを変更して commit した場合など）と `ts_surface_get_crop_uv` はこの `base_buf_w/h`・`content_present` を参照するため、テクスチャアップロード後に `current_buffer` が解放・NULL 化されていてもクロップ UV と論理サイズが維持される。dmabuf の GPU テクスチャ（EGLImage）経路では `wl_buffer` 自体は次コミットまで保持されるが、SHM 経路の release と状態管理を一本化するため `content_present` 判定に統一した。

### 19.3 TOML `[display] scale` と分数スケール・`wl_output` 出力モードの統合

- **設定項目**: `src/config/config.odin` の `Config` に `display_scale: f32`（デフォルト `1.0`）を追加し、`[display]` セクションの `scale` キーとして解析する。値域は `1.0..4.0` 固定で、範囲外や非数値は行番号付きエラーとして拒否し、ライブリロード時は前の設定を維持する。
- **`output_scale_plan`（`src/scene/presentation_scale_policy.odin`）**:
  - `wl_output.scale` に広告する整数スケールは `wl_scale = ceil(scale)`（`1..4` にクランプ）。例: `1.0 → 1`、`1.25 → 2`、`1.5 → 2`、`2.0 → 2`、`3.5 → 4`。
  - `wp_fractional_scale_v1` の `preferred_scale` に広告する 120 分率は `preferred_frac_120 = round(scale * 120)`（`120..480` にクランプ）。例: `1.0 → 120`、`1.25 → 150`、`1.5 → 180`、`2.0 → 240`。
  - この変換は純粋関数として `output_scale_plan` に切り出し、`presentation_scale_policy_test.odin` で 4 代表値と範囲外の丸めを単体テストしている。
- **反映経路（`apply_cfg_to_app`）**: 設定適用（起動時・400ms mtime 監視・`SIGHUP` のすべて）で `scene.output_scale_plan(c.display_scale)` を評価し、`ts_server_set_output_scale(server, plan.wl_scale, plan.preferred_frac_120)` を呼ぶ。
  - C 側（`server_shim.c`）では `s->output_scale`・`s->preferred_frac_120` を更新し、既存の `wl_output` リソースに `wl_output_send_scale` を送ってから `wl_output_send_mode`（`width = logical_w * output_scale`、`height = logical_h * output_scale`、物理サイズ mm も比率換算）を再送する。つまり `wl_output` の mode サイズはバッファピクセル基準（scale=2 のとき `2560x1440`）になり、論理作業領域は `1280x720` のまま保たれる。
  - あわせて `ts_scale_broadcast_preferred(s, preferred_frac_120)` で既存の全 `wp_fractional_scale_v1` オブジェクトへ `preferred_scale` を再送する。既存サーフェスの `frac_scale_120` も新値へ更新し、viewporter 非使用時の論理サイズ再計算に反映する（ライブリロード直後にクライアントへ `configure` が再送される）。整数スケールのみをサポートする従来型クライアントは `wl_output.scale = ceil(scale)` に従って整数倍バッファを描き、コンポジターが論理サイズへスケーリングして表示する。

### 19.4 `wp_presentation` のリフレッシュ周期（`refresh_ns`）動的化

- `server_shim.c` に `output_refresh_mhz`（デフォルト `60000` mHz）と `refresh_ns`（デフォルト `16666667` ns）を追加し、`ts_server_set_refresh_mhz(s, refresh_mhz)` で更新できるようにした。計算式は `refresh_ns = (1000000000000ULL + mhz/2) / mhz`（四捨五入で整数除算の誤差を補正）。例: `120000` mHz → `8333333` ns。
- `wl_output` の `mode` イベントに広告するリフレッシュレートも `s->output_refresh_mhz`（未設定時は 60000）から算出するよう変更し、`wl_output.scale` 変更時の `mode` 再送でも広告値が 60000 に戻らないようにした。
- TTY バックエンド（`tty_shim.c`）では接続された DRM モードのリフレッシュレート（mHz）を `ts_server_set_refresh_mhz` へ渡す経路を追加し、物理ディスプレイのリフレッシュ周期を `wp_presentation` と `wl_output` の両方に使うようにした（M10 テストでは 120 Hz を明示設定して検証）。
- `presentation_shim.c` の `presented` イベントは `s->refresh_ns`（`ts_server_get_refresh_ns`）を使って `refresh_ns` フィールドを埋めるように変更した（M9 までは `16666666` 固定だった）。`presented` のタイムスタンプ自体は引き続きフレーム完了処理時の `CLOCK_MONOTONIC` であり、ハードウェアの実 page-flip タイムスタンプではない点は残課題とする（§19.9）。

### 19.5 最小化・最大化・フルスクリーンの WM 操作と `set_minimized`

- **`xdg_toplevel.set_minimized`**: C シム（`tl_set_minimized`）は `xds->minimized` フラグを立て（既に立っている場合は二重通知せず返る）、`ts_xdg_set_minimized_cb` で登録された Odin の `on_xdg_minimized_cb` を呼ぶ（WM が最小化後の配置・フォーカス移動を一元管理するため）。なお xdg-shell の `xdg_toplevel.state` には `MINIMIZED` に相当する configure state 定数が存在しないため、`configure` の states 配列には状態値を追加せず、サーバー内部の `xds->minimized` フラグと Odin の `Window_Item.is_minimized` で管理する。復帰時には `ts_xdg_clear_minimized_flag` で `xds->minimized` をクリアする。
- **最小化の内部状態と配置・描画・入力の隔離**: Odin の `minimize_window` は対象 `Window_Item` に `is_minimized = true`・`min_seq`（最小化の順番を表す単調増加カウンタ）を付け、`wm.tree_remove` でコンテナツリーからその葉を除去する（兄弟ブランチが畳まれ、残りの窓が空いた領域に再配置される）。同時に対象窓がフォーカス中だった場合は残りの可視・非最小化窓の先頭へフォーカスを移す。リサイズ中に自分が最小化された場合は `end_interactive_resize` を呼ぶ。
- **最小化の扱い（配置・描画・入力）**: 最小化中の窓はタイルツリーの葉から外れ、画面レイアウトの対象外になる。加えて安全のため `compute_tiled_rects`・`apply_layout`・`mapped_ids_ordered`・`surface_visible_on_screen`・`ptr_hit_test`・各描画ループ（通常 4 パス・フルスクリーン層・overview 等）でも `is_minimized` をスキップするよう多層的にガードを入れ、最小化窓が画面に描かれずクリックもされないことを保証する。`on_surface_committed` での `wm.tree_insert` 再挿入やフォーカス処理でも最小化窓は復帰しない。
- **復帰経路**: `Alt+U`（直近に最小化した窓 `min_seq` 最大のものを復帰）で `is_minimized = false` にし、`wm.tree_insert` で現在フォーカス中の窓の隣に葉として再挿入したうえでフォーカスを当てる。また最小化された窓へ外部から `activate`（`on_surface_activate_cb`）や新しい状態要求（`on_xdg_state_cb`）が来た場合も最小化を解除する。
- **WM ショートカットの追加**（`src/wm/wm_state.odin` のアクションと `main.odin` の `handle_wm_action`）:
  - `Alt+F` → フォーカス中窓のフルスクリーン切替（`toggle_focused_fullscreen`: 通常時は `ts_xdg_set_toplevel_bounds_state` 経由または `xdg_toplevel` の状態変更関数で `fullscreen` を立てて `FULLSCREEN` configure を送り、解除時はタイル配置に戻す）。
  - `Alt+X` → 最大化切替（`toggle_focused_maximize`: `maximized` をトグルし、`XKB_KEY_x_upper`（`0x0058`）も修飾キー判定に対応させて CapsLock 下でも動作させる）。
  - `Alt+Z` → フォーカス中窓の最小化（`minimize_window`）。`Alt+U` → 最小化復帰（`restore_last_minimized`）。
  - いずれの状態変更でもクライアントの `set_maximized`／`set_fullscreen` 要求と同様に `ts_xdg_set_toplevel_bounds_state` で C シム側の `xds->maximized/fullscreen` フラグを同期し、`last_cfg_w/h` をリセットして `apply_layout()` から `ts_xdg_send_toplevel_configure`（排他的な `MAXIMIZED`／`FULLSCREEN`／`TILED_*` states とサイズ）を発行する。フルスクリーン進入時は即座に全画面へ収まるようバネを 8 ステップ前進させる（`toggle_focused_fullscreen` 内の `step_springs(0.25)`）。

### 19.6 インタラクティブリサイズ（`xdg_toplevel.resize` と `Alt`＋右ドラッグ）

- **開始トリガー（2 経路）**:
  1. クライアントからの `xdg_toplevel.resize(seat, serial, edges)` リクエスト: `xdg_shim.c` の `tl_resize` が `on_toplevel_resize_edge` フックへ `(surface_id, edges)` を転送し、Odin の `start_interactive_resize(sid, edges, ptr_x, ptr_y)` を呼ぶ。
  2. コンポジターのマウス操作: `Alt`（設定の `modifier.key`）を押したまま右ボタン（`0x111`）を押すと、ヒットした窓を対象に `start_interactive_resize` を開始する。
- **セッション状態と計算（`src/wm/interactive_resize.odin`）**: `App` に `rs_active`・`rs_surface_id`・`rs_edges`・`rs_start_ptr_x/y`・`rs_start_w/h`・`rs_target_w/h` を保持し、開始時に現在の論理幅高を `start_w/h` に記録する。`edges` の下位 4 ビットが 0（`edges` 指定なし）の場合は `BOTTOM | RIGHT`（8|2=10）をデフォルトとする。また最大化中の窓に対してリサイズが始まった場合は先に最大化を解除して通常タイルへ戻してから開始する。ドラッグ中の移動量 `(dx, dy)` に対し、純粋関数 `resize_target_from_drag` が `edges`（`TOP=1, BOTTOM=2, LEFT=4, RIGHT=8` のビットマスク）に応じて `dx/dy` を加減し、`min_w/min_h`（0 は無制約）と `max_w/max_h` でクランプした目標サイズ `(target_w, target_h)` を返す。これも `src/wm/interactive_resize_test.odin` で各エッジ方向・左右反転・min/max クランプ・負サイズガードを単体テストしている。
- **タイル配置への反映**: tessera はタイル型のため、フローティング座標の直接変更ではなく**スプリット比率の更新**に写像する。
  - `Master_Stack` レイアウトでは、ドラッグによる目標幅から `master_ratio = clamp(target_w / 作業領域幅, 0.15, 0.85)` を更新してマスター領域の幅を変える。
  - `BSP` レイアウトでは `tree_apply_focused_target_size(tree, focused_id, target_w, target_h, area)` が、フォーカス中の葉から祖先ブランチをたどって最初に見つかる Horizontal ブランチと Vertical ブランチについて、`tree_branch_rect` で現在のブランチ矩形を求め、目標幅高に合うよう `node.ratio`（左右・上下どちらの子かを見て `target / total` または `(total - target) / total`）を更新する。葉の側（left/right）を考慮するため、左側の葉を右エッジで広げた場合は ratio が増え、右側の葉を左エッジで広げた場合も意図どおり縮む。
  - 目標が更新されるたびに `set_spring_targets_for_all`／`apply_layout` を呼ぶため、隣接窓が即座に滑らかに追従する。
- **終了**: マウスの右ボタン解放（`button == 0x111 && state == 0`）または `Esc` キーで `rs_active = false` にしてセッションを終了する。クライアントからの `xdg_toplevel.resize` で開始した場合もボタン解放で終了するよう状態を持つ。

### 19.7 ビルド・著作権表記の変更（M10）

- `build.sh`: `protocols/viewporter.xml` の存在チェックと `wayland-scanner`（server-header / private-code / client-header）によるコード生成、生成 C を `viewporter-protocol` オブジェクトとして `libshim.a` に追加、`c_shim/viewporter_shim.c` のコンパイル追加、`tests/m10_client.c` を `build/m10_client` へリンク（`viewporter` と `presentation-time` の両方の client protocol オブジェクトをリンク）するブロックを追加した。
- `THIRD_PARTY_NOTICES`: `protocols/viewporter.xml` の著作権表示・MIT ライセンス項目を追記した。

### 19.8 M10 の検証結果

- **単体テスト（4 パッケージすべて rc=0・PASS、計 42 件）**: `src/wm`（18 件、インタラクティブリサイズのエッジ方向別ターゲット計算・min/max クランプ・`Alt+X` 大文字 `X` のキー判定・最小化を含む WM 状態機械を含む）・`src/scene`（16 件、`output_scale_plan` の代表値と `crop_uv_rect` の UV 変換・`y_invert` 組合せを含む）・`src/config`（6 件、`[display] scale` の読み込みと 1.0 未満／4.0 超の拒否を含む）・`src/anim`（2 件）。
- **M10 統合テスト（`./build/tessera --socket ts-m10 --m10-test`、終了コード 0・`[self-test] PASS`）**: `tests/m10_client.c` を `pres`・`vp`・`frac`・`win`・エラー検証用 5 モード（`vp-dup`・`vp-badval`・`vp-badsize`・`vp-oob`・`vp-nosurf`）で段階的に起動して以下を確認した。
  - **`wp_presentation` 120 Hz**: `ts_server_set_refresh_mhz(..., 120000)` 設定下で `wl_output` の mode refresh が `120000` mHz を広告し、`presented` の `refresh_ns` が `8333333` であること（`presented=1 discarded=0`）を確認した。
  - **`wp_viewporter` クロップと no-attach commit**: 4 象限を赤（TL）・緑（TR）・青（BL）・黄（BR）に塗った 200×200 バッファを Stage 0（viewport 無効状態または未クロップ）で表示し、4 点のピクセル値（`red=(216,30,30)`・`green=(30,184,40)`・`blue=(30,50,216)`・`yellow=(230,200,24)`）が一致することと `/tmp/m10_1_vp_full.ppm` の目視で 4 象限を確認した。Stage 1 で `set_source(100*256, 0, 100*256, 100*256)` + `set_destination(120, 80)` を設定すると論理サイズが `120x80` になり、確定 UV が `(0.500,0.000)-(1.000,0.500)`（右上象限）となること、レイアウト内の 4 サンプリング点がすべて緑（右上象限のみが切り出されていること）を確認し `/tmp/m10_2_vp_crop.ppm` を保存・目視した。続く Stage 2 で attach なしに `set_destination(160, 90)` だけを commit してもクロップ内容が維持される（`/tmp/m10_3_vp_noattach.ppm`）ことを検証した。ここが §19.2 の `content_present`／`base_buf_w/h` 導入の契機となった。
  - **`[display] scale` ライブリロードと `fractional_scale`**: `frac` クライアントは初期 `preferred_scale=120` を受け取り、設定ファイルを `scale = 1.5` に書き換えて `SIGHUP` で再読込すると `preferred_scale=180` が、`scale = 1.25` へ書き換えると `preferred_scale=150` が再送されること、および `wl_output` の `scale`・`mode` が scale=1 時 `1`・`1280x720` → scale=2 時 `2`・`2560x1440` へ更新されること（`M10_FRAC_UPDATES_OK count=3`）を確認した。
  - **最小化・復帰・最大化・リサイズ**: `win` クライアント（`Alt` キー状態とは独立の確実なショートカット検証を兼ねてショートカットも送信）の `xdg_toplevel.set_minimized` で `is_minimized=true`・タイルツリーからの葉除外・フォーカス移動が起き、`Alt+U` でツリーへ復帰することを確認した。`Alt+X` で `MAXIMIZED` が設定され作業領域サイズ `1280x720` の configure が届くこと（`/tmp/m10_4_minimized.ppm` は最小化中で背景のみ・`/tmp/m10_6_fullscreen.ppm` はフルスクリーンの青面になることを目視確認）、`xdg_toplevel.resize` 要求によるインタラクティブリサイズでセッションが開始して `master_ratio` が `0.580` から `0.674` へ変わりボタン解放で終了すること、および `Alt`＋右ドラッグの開始・移動・解放終了が機能することを検証した。
  - **プロトコルエラー 5 種**: `vp-dup`（`viewport_exists` = `0`・iface `wp_viewporter`）、`vp-badval`（`50.5` ピクセルや負値などの `bad_value` = `0`・iface `wp_viewport`）、`vp-badsize`（destination 未設定で小数の source 高・幅 → `bad_size` = `1`・iface `wp_viewport`）、`vp-oob`（source 右下がバッファを超過 → `out_of_buffer` = `2`・iface `wp_viewport`）、`vp-nosurf`（破棄済み surface に対する viewport 操作 → `no_surface` = `3`・iface `wp_viewport`）がすべて期待どおりのエラーコードとインターフェース名で切断されたことを `wl_display_get_protocol_error` で確認した。
- **回帰テスト（10 本すべて PASS・終了コード 0）**: `--m9-test`（M10 の viewport 併用 fractional 描画経路に更新した `m9_client scale` 含む）・`--m8-test`・`--m7-test`・`--self-test --spawn-foot`・`--m3-test --config /tmp/tessera-m3-test.toml`・`--m3b-test`・`--m3b-test --fcitx`（実 fcitx5+mozc）・`--m5-test`・`--m6-test`・`--m10-test` がすべて PASS した。テストクライアントからのプロトコルエラー切断時に Wayland サーバーが標準出力へ出す `error in client communication (pid ...)` はエラーケース検証の期待されるログであり、テスト失敗ではない。

### 19.9 M10 の制約・残課題

- **単一出力モデル・スケール切替の即時性**: `wl_output` は 1 つ（単一モニター／単一ネスト窓）で、`[display] scale` はその出力に一律に適用される。per-output の `preferred_frac_120` やモニター間のドラッグ移動時の自動切替は未実装。`output_scale_plan` は `scale` 小数部をそのまま `wl_output.scale` の小数にできないため、整数スケールのみを参照する古いクライアントでは `ceil(scale)` が整数広告される（その場合は整数 2x バッファをテクスチャ化して論理サイズへ縮小表示するため文字は滑らかになる）。
- **`presented` の時刻精度**: `refresh_ns` は `output_refresh_mhz` から算出されるようになったが、`presented` の `sec/nsec` はフレーム完了処理（`wl_surface.frame` 完了と同じタイミング）での `CLOCK_MONOTONIC` 取得値であり、実際の scanout／page-flip ハードウェアタイムスタンプではない。ネスト時の親 Wayland への同期や VRR のフレーム間隔計測も未対応。
- **タイル型インタラクティブリサイズの写像限界**: ドラッグは浮動窓のような自由な矩形変更ではなく、最寄りのスプリット比率（`Master_Stack` では `master_ratio`、BSP では最寄りの H／V ブランチ）へ写像するため、同じリサイズでも複雑な分割構造や左／上エッジを選んだ場合は影響する葉の位置が直感とずれることがある。また `xdg_toplevel.move`（インタラクティブ移動）は未実装で、タイル型では現状 no-op のままとしている。
- **最小化のタスクバー／ラン状表示**: 最小化した窓はタイルツリーから外れて復帰は `Alt+U`（または activation／状態要求）のみで、最小化アイコンやタスクバー上のラベル描画はコンポジターにはない（外部パネルは `xdg_toplevel` の標準イベントで最小化状態を追う設計だが、`wp_wayland` 標準のタスクバー列挙プロトコル自体は範囲外）。
- **実機 TTY／実モニター検証**: 本マイルストーンの検証はすべて WSLg nested（`LIBGL_ALWAYS_SOFTWARE=1`）で行っており、実機 KMS の 120Hz モード切替・リフレッシュ周期計測・4K パネル上での `wp_viewporter` クロップ表示品質は未検証である。
