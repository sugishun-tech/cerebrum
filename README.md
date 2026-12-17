# Cerebrum ＋ Kifu Chess

Debian 13 amd64 向けの UCI チェスエンジンと日本語チェス盤。対局はオフラインで完結する。

## チェス盤で対局する

[Releases](https://github.com/sugishun-tech/cerebrum/releases) からエンジン同梱の `cerebrum-board` を取得し、保存先で実行する。ファイル名の版番号はダウンロードしたものに合わせる。

```sh
sudo apt install ./cerebrum-board_0.7.0_amd64.deb
kifu-chess
```

初期設定は白が自分、黒が Cerebrum。黒で指すには「担当を交換」を押す。[操作と棋譜の保存](gui/README.md)

## 手持ちの GUI で使う

[Releases](https://github.com/sugishun-tech/cerebrum/releases) の単体版を `sudo apt install ./cerebrum-engine_0.7.0_amd64.deb` で入れ、GUI に `/usr/bin/cerebrum` を UCI エンジンとして登録する。

## ソースから試す

展開先で実行する。`curl` と `ca-certificates` は評価用の重みの初回取得にだけ使う。

```sh
sudo apt install build-essential curl ca-certificates
make -j4 native
./cerebrum-native go depth 12
```

[ビルド・UCI の使い方](docs/guide.md) · [開発・配布](docs/development.md) · [対局と速度の検証](docs/results-v7.md) · [変更履歴](CHANGELOG.md) · [GPLv3](LICENSE)
