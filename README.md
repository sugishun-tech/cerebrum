# Cerebrum

Debian 13 amd64 用の UCI チェスエンジン。日本語チェス盤 Kifu Chess も同梱。

[Releases](https://github.com/sugishun-tech/cerebrum/releases) から用途に合う deb を一つ選び、保存先で実行する。ファイル名の版番号は取得したものに合わせる。

| 使い方 | インストール | 起動・設定 |
|---|---|---|
| 付属のチェス盤で指す | `sudo apt install ./cerebrum-board_0.8.0_amd64.deb` | `kifu-chess`。白が自分、黒が CPU。「担当を交換」で交代 |
| 他の GUI で使う | `sudo apt install ./cerebrum-engine_0.8.0_amd64.deb` | UCI エンジンに `/usr/bin/cerebrum` を登録 |

ソースから試す場合は展開先で実行する。初回は評価用の重みをダウンロードする。

```sh
sudo apt install build-essential curl ca-certificates
make -j4 native
./cerebrum-native go depth 12
```

[チェス盤と棋譜](gui/README.md) · [ビルドと UCI](docs/guide.md) · [開発・配布](docs/development.md) · [検証結果](docs/results-v8.md) · [変更履歴](CHANGELOG.md) · [GPLv3](LICENSE)
