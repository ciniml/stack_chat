# プロジェクト作業履歴

ESP-IDF 上の BLE すれ違い通信プロトタイプ実装ジャーナル。最初は M5Stack ATOM S3
向けの BLE Mesh サンプルとして始まり、最終的に `stack_chat` という Component
Registry 公開可能な独立コンポーネントへと再構成された。

## 全体タイムライン

| コミット | 内容 |
|---|---|
| `f1ce078` | **Phase A/B 初期実装**。ESP-BLE-Mesh の OnOff Server サンプルを ATOM S3 向けに C++23 で移植 + Vendor モデル送受信 |
| `8670865` | `ble_mesh/` サブディレクトリへ整理 (将来別サンプルを並列に置くため) |
| `666ffc2` | **BLE Adv すれ違い通信** サンプル新規追加。NimBLE + BLE 5 Extended Advertising + Coded PHY (S=2 要求 → 後で S=8 fallback) |
| `685167e` | 8 種のメッセージテーブル + 10〜60 秒ランダムチャット + S=2 選択撤回 (ESP32-S3 が HCI V2 非対応のため) |
| `7963288` | フレームを **可変長テキスト対応**、2 advertising instance による冗長送信、Heartbeat 廃止、seq# トレース |
| `932b2f1` | BLE 通信処理を **`stack_chat` コンポーネント** に切り出し (`atom_ble_mesh/components/stack_chat/` に配置) |
| `53beeef` | `std::expected` を独自 `atom::expected` (`components/atom_compat/`) で置換、cxx_std_20 へ |
| `f8f74f7` | `ble_mesh` 側のビルドが 5.x で破綻していた問題を `set(COMPONENTS main)` で修正 (`MINIMAL_BUILD` は 6.0 専用) |
| `c26f5c1` | `stack_chat` の通信タイミングを **実行時変更可能**に (`set_random_chat_range`, `set_peer_timeout`) |
| `b84f0f5` | 名前空間リネーム: `atom::adv` → `stack_chat`、`atom::expected` → `std_compat::expected` (コンポーネント名 `atom_compat` → `std_compat`)、`CONFIG_ATOM_*` → `CONFIG_STACK_CHAT_*`、NVS namespace `atom_adv` → `stack_chat` |
| `e5d09d2` | `stack_chat` の README (日本語デフォルト + 英語版、相互リンク) |
| `5017d7e` | 工場 API を `std::reference_wrapper` ベースに ( `expected<T&, E>` の非標準特殊化は撤回し C++23 標準準拠サブセットへ) |
| `052470b` | `ble_mesh/` と `PLAN.md` を削除 (作業対象が BLE Adv 系に移行したため) |
| `5d14fec` | Component Registry 公開向けリパッケージ: `std_compat` を `stack_chat/include/expected.hpp` に取り込み、`LICENSE` (Apache-2.0) と `idf_component.yml` 追加、`include/` と `src/` に分離、`ble_adv/` を `examples/ble_adv/` に移動 |
| `fbb741d` | GitHub Actions で push 時に IDF 5.4 / 6.0 の両方で `examples/ble_adv` をビルド検証 |
| `15f5ba5` | リポジトリルートの `README.md` / `README.en.md` を `components/stack_chat/README.md` 等への symlink にして両方の閲覧経路で同じ文書を見せる |

---

## 設計決定の流れ

### Phase 1: BLE Mesh ノード (ATOM S3)

- ESP-IDF 6.0 + Bluedroid + ESP-BLE-Mesh
- C++23 + `std::expected`、clang-format (LLVM/IndentWidth=4/ColumnLimit=120)
- ATOM S3 ハード抽象: WS2812 (GPIO35) + ボタン (GPIO41)。`espressif/led_strip` 利用
- OnOff Server (1 element) + Vendor Server/Client (可変長 payload) を同居
- 動作確認済: プロビ → OnOff 双方向 → Vendor 双方向

### Phase 2: BLE Adv すれ違い通信

ユーザの「Provisioner 不要、自動メッシュ参加、すれ違い通信」要件から方針転換:

- **Provisioner 不要なら BLE Mesh より生 Adv の方が向いている**と判断
- 採用: BLE 5.0 Extended Advertising + Coded PHY (long range)
- 別プロジェクト `ble_adv/` として並列に。**NimBLE 採用** (BLE-only でフットプリント小)

#### フレーム設計の進化

1. **v1 (msg_id 形式)**: 固定 18 バイト、`flags` バイトに 0〜7 のメッセージ ID
   - メッセージ本文は送受信両端のテーブルからローカルで引く
2. **v2 (可変長テキスト)**: ユーザ要望で本文をフレームに inline 化
   - `flags` を `text_len` にリネーム、最大 200 バイトのテキストを直接送信
   - Coded PHY の 254 バイト枠に余裕で収まる
3. **冗長送信の追加**: SCAN_RESP 案 → BLE 仕様 (scannable では primary AD にデータ不可) で頓挫 → **2 つの advertising set による並行送信** に変更。`PeerTable` に `prev_seq` を持たせ「instance 1 経由の取りこぼし回収」を `GapFilled` として検出

#### 通信制御の進化

- 当初: Heartbeat (5 秒周期) + ButtonPress バースト
- 変更: ユーザ要望で **Heartbeat 廃止**。RandomChat (10〜60 秒ランダム) と ButtonPress のみに簡素化
- 起動時に即 RandomChat を 1 回送出して空中に存在を残す方式
- 各 push で seq# が +1 (Heartbeat 復帰の二重 push を排除)
- `set_random_chat_range` / `set_peer_timeout` で実行時調整可

### Phase 3: コンポーネント化と Registry 対応

#### 名前空間 / API 整理

- `atom::adv` → `stack_chat`、`atom::expected` → `std_compat::expected`
- ハードウェア抽象 (`atom::Board`, `atom::LedColor` 等) は ATOM S3 由来として `atom::` 維持
- 工場メソッド (`NodeId::instance` / `BleAdv::init`) の戻り値:
  - 最初は `T*` (非 null 保証だが型では表現できず)
  - 非標準の `expected<T&, E>` 特殊化を試したが、C++23 std::expected は T に参照型不可
  - **`std::reference_wrapper<T>` ベース** に落ち着き、`std_compat::expected` を真の標準サブセット化

#### ESP-IDF 5.4.2 / 6.0 デュアル対応

- 5.x は `std::expected` (C++23) を採用できない → `std_compat::expected` シムが価値を持つ
- `MINIMAL_BUILD` プロパティは 6.0 のみ → `set(COMPONENTS main)` で代替
- 両 IDF 系列で `ble_adv` / `ble_mesh` が通る状態を維持
- 最終的に CI (`espressif/esp-idf-ci-action`) で `release-v5.4` / `release-v6.0` を matrix ビルド

#### Registry 公開準備

- `components/std_compat/` を `components/stack_chat/include/expected.hpp` に統合 (依存削減)
- `LICENSE` (Apache-2.0) と `idf_component.yml` (URL は `ciniml/stack_chat`) を追加
- `include/` / `src/` 分離レイアウトに変更
- `ble_adv/` を `examples/ble_adv/` に降格 (Espressif 「component + examples/」 慣例)
- `examples/ble_adv/CMakeLists.txt` で `EXTRA_COMPONENT_DIRS=../../components` 経由で in-tree 参照

---

## 最終リポジトリ構成

```
ciniml/stack_chat (= リポジトリルート)
├── .clang-format
├── .github/workflows/build.yml   IDF 5.4 / 6.0 マトリクスビルド
├── .gitignore
├── JOURNAL.md                    この文書
├── LICENSE  -> components/stack_chat/LICENSE     (symlink にしてもよい)
├── Makefile                      examples/ble_adv 用 wrapper
├── README.md     -> components/stack_chat/README.md     (symlink)
├── README.en.md  -> components/stack_chat/README.en.md  (symlink)
├── components/
│   └── stack_chat/               ★ Registry 公開対象コンポーネント
│       ├── CMakeLists.txt
│       ├── Kconfig
│       ├── LICENSE                       (Apache-2.0)
│       ├── README.md / README.en.md
│       ├── idf_component.yml             (ciniml/stack_chat メタデータ)
│       ├── include/                      ← 公開ヘッダ
│       │   ├── ble_adv.hpp
│       │   ├── expected.hpp
│       │   ├── frame.hpp
│       │   ├── node_id.hpp
│       │   └── peer_table.hpp
│       └── src/                          ← 実装
│           ├── ble_adv.cpp
│           ├── node_id.cpp
│           └── peer_table.cpp
└── examples/
    └── ble_adv/                  ATOM S3 向けデモプロジェクト
        ├── CMakeLists.txt        (EXTRA_COMPONENT_DIRS=../../components)
        ├── partitions.csv
        ├── sdkconfig.defaults
        ├── sdkconfig.defaults.esp32s3
        └── main/
            ├── CMakeLists.txt
            ├── Kconfig.projbuild        (LED/Button GPIO のみ)
            ├── idf_component.yml         (espressif/led_strip)
            ├── main.cpp                  (アプリ層 wiring)
            └── board.{hpp,cpp}           (WS2812 + Button)
```

---

## 動作確認済の事項

- **OnOff Server** (BLE Mesh 版): nRF Mesh アプリで Provisioning → OnOff Set による LED 色変化を確認
- **Vendor Server/Client** (BLE Mesh 版): 2 台間で Vendor message の双方向送受信
- **BLE Adv RandomChat / ButtonPress**: 2 台で受信ログ確認、長文 (~117 文字) も到達
- **`GapFilled`** 経路: instance 1 (previous frame) 経由で取りこぼし 1 フレームを復元
- **Factory Reset**: 長押しで NVS の `node_uuid` を消去し再起動 → 新 UUID 採番

---

## 公開手順 (まだ実施していない作業)

1. `git remote add origin git@github.com:ciniml/stack_chat.git`
2. `git push -u origin main` + `git tag stack_chat-v0.1.0 && git push --tags`
3. ESP Component Registry でアカウント作成 → API Token を `IDF_COMPONENT_API_TOKEN` に設定
4. `cd components/stack_chat && compote component upload --namespace ciniml --name stack_chat`
5. (任意) CI ワークフローにタグ push 時の自動 upload ジョブを追加

---

## 既知の制約

- **NimBLE 専用**: 同一ビルド内で Bluedroid と共存できない
- **Coded PHY の S=2 / S=8 は選べない**: ESP32-S3 が BLE 5.2 HCI V2 非対応
- **空中は平文**: 認証 / 暗号化なし。必要ならアプリ層で AES-CCM 等
- **PEER_TABLE_SIZE はコンパイル時固定**: `std::array` の非型テンプレート引数で使用
- **NodeUUID は機器ごと固定**: NVS を消すか `regenerate_and_restart()` で再生成

---

## まだ手をつけていないアイデア

- アプリ提供の任意テキストを送信できる API (`send_button_press(std::string_view)` 等)
- マルチホップ転送 (TTL + OrigUUID で repeater 化)
- AES-CCM 認証付き暗号化レイヤ
- ボード抽象を共有コンポーネント化 (現状 `examples/ble_adv/main/board.{hpp,cpp}` のみ)
- 複数チップ対応の CI matrix 拡張 (c3 / c6 / h2)
