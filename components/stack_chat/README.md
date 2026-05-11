# `stack_chat` — コネクションレス BLE 同報通信

> English: [README.en.md](README.en.md)

ESP-IDF 用の小さな「BLE スワーム・チャット」コンポーネント。各ノードが短いテキスト
フレームを **BLE 5 エクステンデッド・アドバタイズメント (Coded PHY)** として送出
し、同種のフレームをパッシブ・スキャンで拾い合う構成。Provisioner も GATT 接続も
鍵交換も無く、電源を入れた瞬間からスワームに参加する。

送信側は **3 つのアドバタイジング・セット (advertising set)** を並行で動かす:

- **インスタンス 0 (current chatter)**: 最新の `RandomChat` フレーム
- **インスタンス 1 (previous chatter)**: 直前の `RandomChat` フレーム — 受信側
  が 1 パケット落としてもこちらから復元できる
- **インスタンス 2 (Hello)**: ノードの存在通知。コントローラが固定間隔で連続的に
  再送し続ける

受信側は `RandomChat` を `(NodeUUID, SeqNum)` の組で重複排除し、`Hello` は
**テキストの FNV-1a 32 ビットハッシュ** で重複排除する (Hello は常に出続けるので
ハッシュが変わった時だけアプリケーション・コールバックを呼ぶ)。

ホストスタックは **NimBLE** 専用。`bt` / `nvs_flash` / `esp_timer` といった
ESP-IDF コンポーネントに依存する。同一ファームウェア内で Bluedroid と共存させる
ことはできない。

---

## 主な特徴

- **コネクションレス・ブロードキャスト**: ペアリング不要・Provisioner 不要、電源 ON
  で即参加
- **Coded PHY (long range)** をデフォルト採用 (コントローラが S=2/S=8 を自動選択)
- **永続 8 バイト NodeUUID** (初回起動時にランダム生成 → NVS 保存)
- **3 つのアドバタイジング・セット**: current chatter / previous chatter (1 フレーム
  分の冗長送出) / 連続 Hello ビーコン
- **メッセージ種別**:
  - `Hello`: ノードの存在通知。専用アドバタイジング・セットで常時送出される
    ビーコン。テキストは `send_hello()` で差し替え可能で、受信側はハッシュが
    変わった時だけコールバックを受け取る
  - `RandomChat`: 10〜60 秒のランダムタイマで発火する短いチャット。実行時に
    範囲変更可
- **ピア毎の重複排除**: RandomChat はシーケンス番号 + ギャップ検出、Hello は
  テキストの FNV-1a 32 ビットハッシュ
- **実行時にタイミング調整可** (C++ setter)

---

## フレームフォーマット (on-air)

マニュファクチャラ・スペシフィック・データ (AD type `0xFF`) のエントリ 1 個として
1 フレームを送る。

```
offset  size  field
------  ----  ------------------------------------------
   0     2   Company ID (0x02E5, Espressif, little-endian)
   2     1   Magic     (0xA7)
   3     1   Version   (0x01)
   4     8   NodeUUID
  12     4   SeqNum    (little-endian, RandomChat は push 毎に単調増加、
                       Hello は常に 0 — Hello はハッシュで重複排除する)
  16     1   MsgType   (0x02 Hello / 0x03 RandomChat)
  17     1   TextLen   (N, 0..kMaxTextLen)
  18     N   Text      (UTF-8、ヌル終端なし)
```

最大ペイロード: ヘッダ 18 B + テキスト 200 B = 218 B。Coded PHY の AUX_ADV_IND
上限 (254 B) に余裕で収まる。

### Hello フレーム (MsgType = 0x02) の取り扱い

`Hello` はノードの存在通知ビーコンで、他の 2 種類のチャター・フレームとは送出
方法も重複排除の方式も異なる:

- **送信側**: 専用のアドバタイジング・インスタンス 2 (SID=2) に常駐させ、
  コントローラが約 200 ms 間隔で **同じフレームを連続再送し続ける**。テキストを
  差し替えたい場合は `BleAdv::send_hello()` を呼ぶと別の文を選んで再パックし、
  インスタンス 2 のデータが更新される。
- **SeqNum**: 常に **0 で固定**。Hello は連続送信されるため seq# による
  「進行/取りこぼし」概念が意味を持たない。値はパースされるが受信側で無視される。
- **受信側の重複排除**: テキストペイロード `Text[0..TextLen-1]` の
  **FNV-1a 32 ビットハッシュ** を計算し、ピア (`NodeUUID`) ごとに保存する。
  ハッシュが前回値と異なる時だけ `on_peer_event` が `NewMessage` で呼ばれ、
  同じ時は `Ignored` で返る (連続再送のフレームをアプリ層に流さない)。
  そのピアからの初フレームの時は `NewPeer` を返す。
- **生存確認**: Hello フレームを受け取った時点で (たとえ `Ignored` であっても)
  そのピアの `last_seen_us` は更新される。Hello が常時飛んでいる限り、ピアは
  電波到達圏内に居る間は `peer_timeout` でロストしない。
- **チャター系との独立性**: `Hello` は seq# 空間に参加せず、`PeerTable::observe`
  ではなく `PeerTable::observe_hello` を通る。チャターの `prev_seq` /
  `GapFilled` ロジックには一切干渉しない。

---

## 公開 API (すべて `namespace stack_chat`)

### 型・定数 — [frame.hpp](frame.hpp)

```cpp
enum class MsgType : uint8_t {
    Hello      = 0x02, // ノードが自身の存在を周囲に通知
    RandomChat = 0x03,
};

inline constexpr size_t kNodeUuidLen = 8;
using NodeUuid = std::array<uint8_t, kNodeUuidLen>;

inline constexpr size_t kMaxTextLen = 200;
```

### 永続 NodeUUID — [node_id.hpp](node_id.hpp)

```cpp
class NodeId {
public:
    // NVS namespace "stack_chat", key "node_uuid" から 8 バイト UUID を読み込む。
    // 無ければランダム生成して保存する。成功時はプロセス内シングルトンへの
    // `std::reference_wrapper` を返す (`std::expected` は仕様上参照型 T を
    // 直接持てないため)。`.get()` で `NodeId&` に変換できる。参照先の本体は
    // プログラム終了まで有効。
    static std_compat::expected<std::reference_wrapper<NodeId>, esp_err_t> instance();

    std::span<const uint8_t, kNodeUuidLen> uuid() const;

    // 永続化された UUID を消して再起動する。成功時は戻らない。
    std_compat::expected<void, esp_err_t> regenerate_and_restart();
};
```

### ピア重複排除テーブル — [peer_table.hpp](peer_table.hpp)

```cpp
struct PeerInfo {
    NodeUuid uuid;
    uint32_t last_seq;     // RandomChat
    uint32_t prev_seq;
    bool     has_prev;
    uint32_t hello_hash;   // Hello テキストの FNV-1a 32
    bool     has_hello;
    int64_t  last_seen_us;
    int8_t   last_rssi_dbm;
    bool     in_use;
};

class PeerTable {
public:
    enum class ObserveResult {
        Ignored,    // RandomChat: dup seq / Hello: 同一 hash (受領済)
        NewPeer,    // この UUID からの初フレーム
        NewMessage, // RandomChat: seq 進行 / Hello: hash 変化
        GapFilled,  // RandomChat 専用。last_seq より古いが prev_seq より
                    // 新しい (インスタンス 1 から取りこぼし回収)
    };
    // ...
};
```

`PeerTable` 本体はコンポーネント内部で管理される。呼び出し側はレシーブ・コールバック
経由で `PeerInfo` と `ObserveResult` を受け取る。

### メイン API — [ble_adv.hpp](ble_adv.hpp)

```cpp
using PeerEventCallback = std::function<void(
    const PeerInfo&        peer,
    MsgType                type,
    std::span<const uint8_t> text,   // コールバック内のみ有効
    PeerTable::ObserveResult result)>;

// ピアが `peer_timeout` 経過の無音で失効した際、purge ループから 1 回だけ
// 呼ばれる。引数はスロット破棄直前のスナップショット。
using PeerLostCallback = std::function<void(const PeerInfo& peer)>;

struct BleAdvConfig {
    NodeUuid           node_uuid;
    PeerEventCallback  on_peer_event;
    // 任意。設定しない場合、ピアの失効はサイレントに行われる。
    std::optional<PeerLostCallback> on_peer_lost;
};

class BleAdv {
public:
    // 成功時はプロセス内シングルトンへの `std::reference_wrapper` を返す。
    // `.get()` で `BleAdv&` に変換できる。参照先はプログラム終了まで有効。
    static std_compat::expected<std::reference_wrapper<BleAdv>, esp_err_t> init(BleAdvConfig cfg);

    // Hello のテキストを差し替える。Hello は専用アドバタイジング・セットで
    // 常時送出されており、テキストを変更すると周囲のノードはハッシュ変化を
    // 検出して `on_peer_event` を発火する。どのタスクからでも呼んで良い。
    std_compat::expected<void, esp_err_t> send_hello();

    // RandomChat フレームを即時 1 回送出する (通常の 10〜60 秒ランダムタイマ
    // と独立にトリガできる)。次回の自動 RandomChat は再スケジュールされる。
    // ユーザ操作などの単発イベントをチャターとして流すのに向く。
    std_compat::expected<void, esp_err_t> send_random_chat();

    // 実行時チューニング。Kconfig 値が起動時のデフォルト。
    void set_random_chat_range(std::chrono::milliseconds min,
                               std::chrono::milliseconds max);
    std::pair<std::chrono::milliseconds, std::chrono::milliseconds>
         random_chat_range() const;

    void                      set_peer_timeout(std::chrono::milliseconds timeout);
    std::chrono::milliseconds peer_timeout() const;
};
```

---

## 基本的な使い方

```cpp
#include <chrono>
#include "esp_log.h"
#include "nvs_flash.h"

#include "ble_adv.hpp"   // stack_chat::BleAdv ほか
#include "frame.hpp"
#include "node_id.hpp"

using namespace std::chrono_literals;

extern "C" void app_main() {
    // 1) NodeId が NVS を触る前に NVS を初期化しておく
    ESP_ERROR_CHECK(nvs_flash_init());

    // 2) 永続 UUID を取得 (初回起動なら生成)
    auto& node = stack_chat::NodeId::instance()->get();  // ここでは成功前提
    ESP_LOGI("APP", "uuid=%02x%02x...", node.uuid()[0], node.uuid()[1]);

    // 3) BleAdv の設定
    stack_chat::BleAdvConfig cfg;
    std::copy(node.uuid().begin(), node.uuid().end(), cfg.node_uuid.begin());
    cfg.on_peer_event = [](const stack_chat::PeerInfo&        peer,
                           stack_chat::MsgType                type,
                           std::span<const uint8_t>           text,
                           stack_chat::PeerTable::ObserveResult result) {
        using R = stack_chat::PeerTable::ObserveResult;
        if (result == R::Ignored) return;  // 重複した連続送信は無視

        const char* kind = (type == stack_chat::MsgType::Hello) ? "Hello" : "RandomChat";
        ESP_LOGI("APP", "%s from %02x%02x... rssi=%d \"%.*s\"",
                 kind, peer.uuid[0], peer.uuid[1], peer.last_rssi_dbm,
                 static_cast<int>(text.size()),
                 reinterpret_cast<const char*>(text.data()));

        if (type == stack_chat::MsgType::Hello && result == R::NewMessage) {
            // 既知ピアの Hello テキストが差し替わった (FNV-1a 32 ハッシュが変化)
            ESP_LOGI("APP", "  hello hash=%08x", static_cast<unsigned>(peer.hello_hash));
        }
    };

    // 3b) (任意) ピアが peer_timeout 経過の無音で失効した時の通知。
    //     std::optional なので未設定でよい。
    cfg.on_peer_lost = [](const stack_chat::PeerInfo& peer) {
        ESP_LOGW("APP", "peer lost %02x%02x... (last rssi=%d)",
                 peer.uuid[0], peer.uuid[1], peer.last_rssi_dbm);
    };

    // 4) アドバタイズメント + スキャンを起動。内部 FreeRTOS タスクが立ち上がり、
    //    RandomChat 送出と重複排除テーブルの purge を駆動する。
    auto& adv = stack_chat::BleAdv::init(std::move(cfg))->get();

    // 5) (任意) ボタン押下などで RandomChat を 1 回即時送出する
    //    adv.send_random_chat();
    //    // または Hello テキストを差し替える (周囲はハッシュ変化で気付く)
    //    adv.send_hello();

    // 6) (任意) 実行時にタイミングを調整する
    //    adv.set_random_chat_range(2s, 5s);
    //    adv.set_peer_timeout(30s);
}
```

### `on_peer_lost` の挙動メモ

- 呼ばれるのは `purge_stale` の中 (約 `peer_timeout / 2` 周期、既定 45 秒)。実時間と
  しては「無音から最短 `peer_timeout`、最大 `peer_timeout * 1.5`」の幅で失効する。
- Hello が連続して飛んでくる限り `observe_hello` が `last_seen_us` を更新するので、
  圏内のピアは失効しない。`on_peer_lost` が呼ばれるのは実際に圏外/電源断になった
  ときと、Hello を出さない古いファームと混在しているケース。
- 失効後にそのピアが戻ってきた場合は、スロットが再利用され `on_peer_event` で
  `NewPeer` として再通知される。`on_peer_lost` と `NewPeer` のペアで再接続を検知
  できる。
- コールバックは内部 FreeRTOS タスク (`atom_adv_tx`、スタック 4 KB) から呼ばれる。
  ピア・ミューテックスは解放済みなので、コールバックから `BleAdv` の API を呼んでも
  デッドロックしない。長時間のブロック処理 (ネットワーク I/O 等) は別タスクへ
  ディスパッチすること。

### ライフサイクルまとめ

| フェーズ | 主体 | 動作 |
|---|---|---|
| 起動 | 呼び出し側 | `nvs_flash_init()` |
| 起動 | 呼び出し側 | `NodeId::instance()` (初回は生成して NVS 永続化) |
| 起動 | 呼び出し側 | `BleAdv::init(cfg)` — NimBLE 起動。インスタンス 0 に最初の `RandomChat`、インスタンス 2 に最初の `Hello` を載せて連続送出開始、スキャン開始 |
| バックグラウンド | コンポーネント | 既定 10〜60 秒のランダムタイマで新規 `RandomChat` を push、直前フレームはアドバタイジング・インスタンス 1 へ降格 |
| バックグラウンド | コンポーネント | アドバタイジング・インスタンス 2 が `Hello` を固定間隔で連続再送 |
| バックグラウンド | コンポーネント | `peer_timeout / 2` 周期で `purge_stale` を実行し、無音のピアを消す。設定されていれば `on_peer_lost` を失効ピアごとに 1 回呼ぶ |
| イベント | 呼び出し側 | `send_hello()` — Hello テキストを別の文に差し替え (周囲はハッシュ変化で検知) |
| イベント | 呼び出し側 | `send_random_chat()` — RandomChat を 1 回即時送出し、次回自動 push を再スケジュール |
| 受信 | コンポーネント | `RandomChat` は `PeerTable::observe` (seq dedup)、`Hello` は `PeerTable::observe_hello` (hash dedup) を通し、`on_peer_event` で呼び出し側へ通知 |

### 送信テキストについて

現状は `Hello` も `RandomChat` も [frame.hpp](frame.hpp) 内の `kMessages` から
ランダムに 1 件選んで送る (Hello は連続して同じ文が選ばれないよう前回と異なる
ものを優先)。任意テキストを渡す公開 API はまだ無いので、必要なら `send_hello()`
のオーバーロードを追加し、`ble_adv.cpp` の `push_hello_data()` / `push_adv_data()`
まで `std::string_view` を渡すよう拡張する。

---

## 設定

### Kconfig (menuconfig → `Stack Chat (BLE encounter gossip)`)

| シンボル | 既定値 | 範囲 | 実行時変更 |
|---|---|---|---|
| `STACK_CHAT_PEER_TABLE_SIZE` | 32 | 4–256 | 不可 (`std::array` の非型テンプレート引数) |
| `STACK_CHAT_PEER_TIMEOUT_MS` | 90000 | 1000–600000 | 可 (`set_peer_timeout`) |
| `STACK_CHAT_RANDOM_MIN_MS` | 10000 | 1000–600000 | 可 (`set_random_chat_range`) |
| `STACK_CHAT_RANDOM_MAX_MS` | 60000 | 1000–600000 | 可 (`set_random_chat_range`) |

### NVS

| Namespace | Key | 型 | 用途 |
|---|---|---|---|
| `stack_chat` | `node_uuid` | blob (8 B) | 永続 NodeUUID |

`NodeId::regenerate_and_restart()` でキーを削除し再起動する。

---

## コンポーネント依存

```cmake
idf_component_register(
    ...
    REQUIRES  std_compat                       # std::expected シム
    PRIV_REQUIRES bt nvs_flash esp_timer esp_system esp_hw_support)
```

`stack_chat` を利用する側は自身の `idf_component_register()` で
`REQUIRES stack_chat std_compat` を指定する。

---

## 制約・注意事項

- **NimBLE 専用**。同一ビルド内で Bluedroid と共存できない (BLE Mesh など
  Bluedroid を要求するスタックと同居させる場合は、プロジェクトの最上位 CMakeLists で
  `set(COMPONENTS main)` 等を使って `stack_chat` をビルドから外す必要がある)
- **Coded PHY の S=2 / S=8 は選べない**。ESP-IDF 6.0 の ESP32-S3 コントローラが
  BLE 5.2 の HCI V2 (Advertising Coding Selection) コマンドを実装していないため、
  デフォルト符号化 (実機では概ね S=8、最長距離) になる
- **空中は平文**。認証も暗号化も無いので、BLE 5 スキャナがあれば誰でも読めて
  なりすませる。必要ならアプリ層で AES-CCM 等を被せる
- **PEER_TABLE_SIZE はコンパイル時固定**。容量を変えたい場合は Kconfig を変更
  して再フラッシュする
- **NodeUUID は機器ごと固定、フラッシュごとには変わらない**。NVS を消さずに
  再フラッシュしただけでは UUID は維持される。新規 UUID にしたい場合は NVS
  消去か `regenerate_and_restart()` を呼ぶ
