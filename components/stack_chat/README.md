# `stack_chat` — コネクションレス BLE 同報通信

> English: [README.en.md](README.en.md)

ESP-IDF 用の小さな「BLE スワーム・チャット」コンポーネント。各ノードが短いテキスト
フレームを **BLE 5 エクステンデッド・アドバタイズメント (Coded PHY)** として送出
し、同種のフレームをパッシブ・スキャンで拾い合う構成。Provisioner も GATT 接続も
鍵交換も無く、電源を入れた瞬間からスワームに参加する。

受信側は `(NodeUUID, SeqNum)` の組で重複排除する。送信側は **「現在のフレーム」と
「直前のフレーム」を 2 つのアドバタイジング・セット (advertising set) で並行送信**
することで、1 パケット落としても受信側がもう片方から復元できる冗長性を持たせている。

ホストスタックは **NimBLE** 専用。`bt` / `nvs_flash` / `esp_timer` といった
ESP-IDF コンポーネントに依存する。同一ファームウェア内で Bluedroid と共存させる
ことはできない。

---

## 主な特徴

- **コネクションレス・ブロードキャスト**: ペアリング不要・Provisioner 不要、電源 ON
  で即参加
- **Coded PHY (long range)** をデフォルト採用 (コントローラが S=2/S=8 を自動選択)
- **永続 8 バイト NodeUUID** (初回起動時にランダム生成 → NVS 保存)
- **2 つのアドバタイジング・セット** で 1 フレーム分の冗長送出
- **メッセージ種別**: `Hello` (ノードが自身の存在を周囲に通知する。ユーザ操作などを
  契機にアプリ側から発火) と `RandomChat` (10〜60 秒のランダムタイマ。実行時に
  範囲を変更可)
- **ピア毎の重複排除** + シーケンス・ギャップ検出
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
  12     4   SeqNum    (little-endian, push 毎に単調増加)
  16     1   MsgType   (0x02 Hello / 0x03 RandomChat)
  17     1   TextLen   (N, 0..kMaxTextLen)
  18     N   Text      (UTF-8、ヌル終端なし)
```

最大ペイロード: ヘッダ 18 B + テキスト 200 B = 218 B。Coded PHY の AUX_ADV_IND
上限 (254 B) に余裕で収まる。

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
    uint32_t last_seq;
    uint32_t prev_seq;
    bool     has_prev;
    int64_t  last_seen_us;
    int8_t   last_rssi_dbm;
    bool     in_use;
};

class PeerTable {
public:
    enum class ObserveResult {
        Ignored,    // last_seq か prev_seq と重複 (受領済)
        NewPeer,    // この UUID からの初フレーム
        NewMessage, // last_seq より新しい seq
        GapFilled,  // last_seq より古いが prev_seq より新しい
                    // (インスタンス 1 のアドバタイズメントから取りこぼし回収)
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

struct BleAdvConfig {
    NodeUuid           node_uuid;
    PeerEventCallback  on_peer_event;
};

class BleAdv {
public:
    // 成功時はプロセス内シングルトンへの `std::reference_wrapper` を返す。
    // `.get()` で `BleAdv&` に変換できる。参照先はプログラム終了まで有効。
    static std_compat::expected<std::reference_wrapper<BleAdv>, esp_err_t> init(BleAdvConfig cfg);

    // Hello バーストを 1 回送る (ノードが自身の存在を周囲に通知)。
    // どのタスクからでも呼んで良い。
    std_compat::expected<void, esp_err_t> send_hello();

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
        if (result == stack_chat::PeerTable::ObserveResult::Ignored) return;
        ESP_LOGI("APP", "rx from %02x%02x... seq=%u rssi=%d \"%.*s\"",
                 peer.uuid[0], peer.uuid[1],
                 static_cast<unsigned>(peer.last_seq),
                 peer.last_rssi_dbm,
                 static_cast<int>(text.size()),
                 reinterpret_cast<const char*>(text.data()));
    };

    // 4) アドバタイズメント + スキャンを起動。内部 FreeRTOS タスクが立ち上がり、
    //    RandomChat 送出と重複排除テーブルの purge を駆動する。
    auto& adv = stack_chat::BleAdv::init(std::move(cfg))->get();

    // 5) (任意) ボタン ISR / アプリ側で Hello バーストをトリガする
    //    adv.send_hello();

    // 6) (任意) 実行時にタイミングを調整する
    //    adv.set_random_chat_range(2s, 5s);
    //    adv.set_peer_timeout(30s);
}
```

### ライフサイクルまとめ

| フェーズ | 主体 | 動作 |
|---|---|---|
| 起動 | 呼び出し側 | `nvs_flash_init()` |
| 起動 | 呼び出し側 | `NodeId::instance()` (初回は生成して NVS 永続化) |
| 起動 | 呼び出し側 | `BleAdv::init(cfg)` — NimBLE 起動、アドバタイジング・インスタンス 0 で最初の `RandomChat` を送出、スキャン開始 |
| バックグラウンド | コンポーネント | 既定 10〜60 秒のランダムタイマで新規 `RandomChat` を push、直前フレームはアドバタイジング・インスタンス 1 へ降格 |
| バックグラウンド | コンポーネント | `peer_timeout / 2` 周期で `purge_stale` を実行し、無音のピアを消す |
| イベント | 呼び出し側 | `send_hello()` — 次の push を `Hello` (自己紹介) に切り替え、メッセージ表からランダム選択 |
| 受信 | コンポーネント | パース成功フレームを `PeerTable::observe` に通し、`on_peer_event` で呼び出し側へ通知 |

### 送信テキストについて

現状の `Hello` / `RandomChat` は [frame.hpp](frame.hpp) 内の `kMessages`
からランダムに 1 件選んで送る。任意テキストを渡す公開 API はまだ無いので、
必要なら `send_hello()` のオーバーロードを追加し、`ble_adv.cpp` の
`push_adv_data()` まで `std::string_view` を渡すよう拡張する。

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
