ESP-IDF 6.0
esp-ble-mesh
M5Stack ATOM S3向け

まずはチュートリアルを確認してOn Off Server Modelのサンプルを移植する
    https://github.com/espressif/esp-idf/blob/master/examples/bluetooth/esp_ble_mesh/onoff_models/onoff_server/tutorial/BLE_Mesh_Node_OnOff_Server_Example_Walkthrough.md
    ESP-IDF 6.0以下にも同じドキュメントがあるはず
その後、Vendorモデルをつかって、任意の情報をメッシュに加入した機器同士でやりとりする。

実装方針
    C++23をつかう
    std::expectedを適切に利用
    clang-formatでのフォーマット適用 
        フォーマットをユーザーに確認して作成

