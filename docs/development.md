# 開発・検証・配布

[通常のビルド手順](guide.md) を済ませ、ソースのルートで実行する。本体は [src](../src/)、実験用ツールは [tools](../tools/)、回帰試験は [tests](../tests/)、実測記録は [results](../results/) にある。`tests/features/ref.cc` は公式 C++ 版との照合専用で、本体にはリンクしない。

## ビルドの選択

| コマンド | 出力または用途 |
|---|---|
| `make` | 汎用 x86-64 版 `cerebrum`。NNUE の一部は起動時に SIMD を選ぶ |
| `make native` | `cerebrum-native`。ビルド環境の CPU 向けに最適化し LTO を使う |
| `make shared` | `cerebrum-shared`。CPU 専用の省メモリ版。埋め込み重みの一部を読み取り専用のまま使用 |
| `make avx2` | `cerebrum-avx2`。x86-64-v3 が必要 |
| `make pgo` | `cerebrum-pgo`。ベンチマークからプロファイルを生成して再ビルド |
| `make frozen CFG=config.toml` | `cerebrum-frozen`。設定をコンパイル時に固定 |
| `make install PREFIX=$HOME/.local` | 汎用版を `$HOME/.local/bin` に配置 |
| `make bench` | 組み込み局面集を探索 |
| `make micro && ./micro` | [関数別の時間測定](micro.md) |
| `make asan`、`make tsan` | ASan＋UBSan 版と TSan 版を個別にビルド |

コンパイラやフラグを変更するときは先に `make clean` を実行する。Clang での例は `make clean && make CC=clang`。LTO と PGO は GCC を推奨する。

## 探索係数を変更する

```sh
./cerebrum --list-params
./cerebrum --dump-config > my.toml
./cerebrum --validate-config my.toml
./cerebrum --config my.toml --set LMRScale=96 go depth 10
./cerebrum --extended uci
```

設定ファイルは整数のみの TOML サブセット。1 行 1 項目で `LMRScale = 96` のように書く。`#` 以降はコメント。小数・節・配列には対応しない。後の指定を優先する。

`./cerebrum --extended` を起動して UCI から `setoption name Cerebrum.LMRScale value 96` と設定することもできる。引数を指定できない GUI では `make frozen CFG=my.toml` で作った固定版を登録する。[全項目の定義と範囲](parameters.md)

## 検証・対局・自己調整

Python 3.11 以上で、同梱の `gui/chess` を使う。Stockfish との比較には [公式 sf_19](https://github.com/official-stockfish/Stockfish/releases/tag/sf_19) の実行ファイルを別途用意し、下のパスを置き換える。

```sh
sudo apt install python3
export PYTHONPATH="$PWD/gui"
make -j4 test
make verify SF=/path/to/stockfish
make match SF=/path/to/stockfish
make tune
```

外部の Python パッケージを使う場合は、`export PYTHONPATH` の代わりに `sudo apt install python3-venv`、`python3 -m venv .venv`、`. .venv/bin/activate`、`python3 -m pip install -r requirements.txt` を順に実行する。

- [回帰試験](../tests/README.md) は UCI 応答、合法手、局面の復元、終盤表、[NNUE](nnue.md) の評価値を検査する。
- [エンジン間の対局](match.md) では同じ開始局面を先後交替で使う。`make match` の出力先は `results/local-match` に拡張子を付けた 3 ファイル。再試行は `tools/match.py` で `--out` を変える。
- [SPSA による自己調整](tuning.md) は学習用と検証用の局面を分ける。`make tune` は短い動作確認用。
- [最新の対局と速度測定](results-v8.md) に試験条件と結果を、[変更履歴](../CHANGELOG.md) に各版の検証報告へのリンクをまとめた。

## Debian パッケージを作る

Debian 13 amd64 で実行する。次のコマンドは `make clean` を実行して汎用版を作り直す。版番号には先頭に `v` を付けず `X.Y.Z` を渡す。

```sh
bash scripts/debs.sh 0.8.0
(cd dist && sha256sum -c SHA256SUMS)
```

[生成スクリプト](../scripts/debs.sh) は `dist/` に `cerebrum-engine_0.8.0_amd64.deb`、`cerebrum-board_0.8.0_amd64.deb`、`SHA256SUMS` を出力する。両パッケージの UCI 版番号も引数に合わせる。通常のソースビルドに戻す前に `make clean` を実行する。

## GitHub Releases に公開する

[GitHub Actions の設定](../.github/workflows/debian.yml) はプルリクエストと `main` への push で両パッケージをビルド・検査する。リリースには GitHub Actions の有効化とリリースジョブの `contents: write` 権限が必要。

公開前に版番号を確認し、変更点を [CHANGELOG.md](../CHANGELOG.md) に追記する。変更をコミットし、公開対象のコミットに未使用のタグを付けて push すると、検査に合格した両パッケージと `SHA256SUMS` が公開される。タグは `0.8.0` と `v0.8.0` のどちらも使える。同じ版には片方だけを使う。

```sh
git tag 0.8.0
git push origin 0.8.0
```

先頭の `v` はパッケージの版番号から取り除かれる。各数字の余分な先頭ゼロ、プレリリースやビルドの接尾辞は生成スクリプトが拒否する。
