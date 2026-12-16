# Cerebrum ＋ Kifu Chess


Debian x86-64 向けの C17 製 UCI チェスエンジン。GPLv3。Cfish の盤面・探索コードを基に Stockfish 19 の評価ネットワークを C で動かす。0.4.0 の実測では、公式 Stockfish 19 に対する得点率が 1 秒＋毎手 10 ms で旧版の 34.4% から 43.2% に上がった。0.5 秒＋毎手 5 ms では既定設定で勝ち越し、両者の Move Overhead を 1 ms にした再試験では負け越した。全般的に上回るという目標は未達。条件別の対局成績・探索速度・再現方法は [0.4.0 の検証報告](docs/results-v4.md) にまとめた。

## 0.4.0 の変更

- Chess960 の王手判定とキャスリング権、反復履歴、ステイルメイト、UCI 入力、置換表の競合を修正。
- NNUE の差分更新に直近の探索局面を再利用。合法手生成、手の並べ替え、静止探索、評価誤差の補正、時間配分を変更。
- キングとクイーン対キング、キングとルーク対キングの最短詰み表をビルド時に生成。対局中の追加ファイルは不要。
- [回帰試験](tests/README.md) と [対局の生データ](results/v4/) を収録。旧版との区別には比較元のコミット番号を使用。

ローカルで CPU に合わせて最適化するには、展開したディレクトリで次を実行する。初回は評価用の重みを取得する。既に同じ `nn-1a298aa575a0.nnue` があればルートに置いて使える。

```sh
sudo apt install build-essential curl ca-certificates
make -j4 native
./cerebrum-native go depth 12
```

## 配布とリリース

[Releases](https://github.com/sugishun-tech/cerebrum/releases) から必要な deb を選ぶ。以下の 0.4.0 は例。SHA256SUMS と両 deb を同じ場所に置くと `sha256sum -c SHA256SUMS` で照合できる。

ボード版は /usr/lib/kifu-chess/cerebrum を同梱し、単体版と共存可能。旧 kifu-chess パッケージは置き換え対象。起動コマンドは kifu-chess のまま。

GitHub Actions は main への push と PR でテストし、X.Y.Z または vX.Y.Z のタグの push 時に両 deb と SHA256SUMS を公開する。タグの先頭に v があればそれを除いた値を両パッケージと UCI のバージョンに使う。GitHub Actions とリリースジョブの contents: write が必要。

```sh
# 変更をコミットして main に反映後、未使用の番号で実行
git tag v0.4.0
git push origin v0.4.0
```

ローカルでは Debian 13 amd64 で `sudo apt install build-essential curl ca-certificates` の後に `bash scripts/debs.sh 0.4.0` を実行。make clean 後に汎用版をビルドし dist/ に出力する。初回取得ができない場合は [重みの復元方法](docs/nnue.md) を参照。以前のソースに含まれる同名の重みも利用可能。

## チェス盤で対局する

日本語のチェス盤 Kifu Chess を同梱した。配布した Debian パッケージを使う場合は次の2行で起動できる。amd64 用で Cerebrum を含む。

```sh
sudo apt install ./cerebrum-board_0.4.0_amd64.deb
kifu-chess
```

ソースから起動するには初回ビルドが必要。展開したルートで以下を実行する。

```sh
sudo apt install build-essential curl ca-certificates python3 python3-pyqt5 python3-pyqt5.qtsvg fonts-noto-cjk
make -j4
/usr/bin/python3 gui/kifu.py
```

初期設定は白がプレイヤー、黒が Cerebrum。「担当を交換」はプレイヤーと CPU を入れ替え、「盤を反転」は向きだけを変える。盤の上下から白・黒を個別設定できる。Stockfish も選ぶなら `sudo apt install stockfish` で追加するか、手元の実行ファイルを「エンジン設定」で選ぶ。[チェス盤の操作と再パッケージ](gui/README.md)

## 0.2.0 で変更した箇所

- [NNUE の差分更新とベクトル演算](docs/nnue-v2.md)
- [静止探索・枝刈り・探索深さの調整](docs/search-v2.md)
- [AVX-512 対応の手の並べ替え](docs/movepick-v2.md)
- 置換表の更新・置換条件、短時間対局の時間配分、単調時計の採用、ノード時計の単位修正
- [66個の内部設定](docs/parameters.md) と [128局面から重複なしに選ぶ対局試験](docs/match.md)
- [0.2.0 の数値と限界](docs/results.md)、[旧版の記録](docs/results-010.md)

## エンジン単体で使う

Debian 13 amd64 向け。以下のバージョンは例。対局時はオフラインで動作する。

```sh
sudo apt install ./cerebrum-engine_0.4.0_amd64.deb
/usr/bin/cerebrum go depth 12
```

GUI のエンジン追加画面で UCI を選び、`/usr/bin/cerebrum` を登録する。既存の Stockfish と並べて登録できる。物理盤は UCI 対応 GUI や専用ブリッジを介する構成。USB や Bluetooth の機種固有ドライバは含まない。実機での検証は行っていない。

## ソースからビルド

```sh
sudo apt install build-essential curl ca-certificates
make check-net
make -j"$(nproc)"
./cerebrum uci
make -j"$(nproc)" native
./cerebrum-native go depth 12
```

重みは初回に自動取得し、network.sha256 と照合後、コンパイル時に実行ファイルへ埋め込まれる。CPU 固有版を別のマシンにコピーすると未対応命令で終了する場合がある。Clang では `make clean && make CC=clang`。LTO と PGO は GCC を推奨。コンパイラやフラグを変更するときは先に `make clean` を実行する。

| 操作 | 出力または用途 |
|---|---|
| `make` | 汎用 x86-64 版 cerebrum。NNUE の一部は起動時に SIMD を選択 |
| `make native` | cerebrum-native。ビルド環境の CPU と LTO を利用 |
| `make avx2` | cerebrum-avx2。x86-64-v3 を要求 |
| `make pgo` | cerebrum-pgo。ベンチでプロファイルを生成して再ビルド |
| `make frozen CFG=config.toml` | cerebrum-frozen。66個の内部設定を定数化 |
| `make install PREFIX=$HOME/.local` | 汎用版をユーザーの bin に配置 |
| `make bench` | 組み込み局面集での探索 |
| `make micro && ./micro` | 内部関数別の時間測定 |
| `make asan`、`make tsan` | ASan＋UBSan 版、TSan 版を個別にビルド |

## UCI で操作する

`./cerebrum` を引数なしで起動し、順に入力する。最初に uciok、設定反映後に readyok、探索後に bestmove を待つ。先に quit を送ると進行中の探索が止まる。

```text
uci
setoption name Threads value 2
setoption name Hash value 64
setoption name UCI_ShowWDL value true
isready
ucinewgame
position startpos moves e2e4 c7c5
go movetime 1000
```

継続解析は `go infinite`、中断は `stop`、終了は `quit`。Chess960 は局面投入前に `setoption name UCI_Chess960 value true`。Syzygy は `setoption name SyzygyPath value /path/to/tables`。テーブルベースは別途用意する。

標準モードで Stockfish 19 と同じ19項目を同じ順序・型・初期値・範囲で宣言する。完全な挙動互換は未達。探索手順、表示されるハッシュキー、eval の内訳、speedtest の詳細表示、異常入力時の動作などに差がある。NumaPolicy は Linux ワーカーの CPU 割り当てに対応し、Stockfish のネットワーク複製までは行わない。UCI_Elo は強さの段階設定、WDL は推定値であり、Cerebrum 固有の実測校正は未実施。使用可能なメモリと CPU に応じて Hash と Threads を設定する。

## 改造と自動調整

```sh
./cerebrum --list-params
./cerebrum --dump-config > my.toml
./cerebrum --validate-config my.toml
./cerebrum --config my.toml --set LMRScale=96 go depth 10
./cerebrum --extended uci
```

設定ファイルはフラットな整数の TOML サブセット。1行1項目で `LMRScale = 96` の形式。コメントは # 以降。小数・節・配列は非対応。後の指定が優先。拡張モードでは `setoption name Cerebrum.LMRScale value 96` も使える。引数を設定できない GUI には固定版を登録できる。

```sh
sudo apt install python3-venv
python3 -m venv .venv
. .venv/bin/activate
python3 -m pip install -r requirements.txt
make test
make verify SF=/path/to/stockfish
make match SF=/path/to/stockfish
make tune
```

検証用 Python は 3.11 以上。対局と検証で指定する比較相手は別途用意する。再現には [公式 sf_19](https://github.com/official-stockfish/Stockfish/releases/tag/sf_19) の実行ファイルを使う。上記の make tune は小規模な動作確認用。大規模実験、再開、学習局面と検証局面の分割は下記を参照。

- [66項目の設定仕様](docs/parameters.md)
- [自己対局と SPSA](docs/tuning.md)
- [直接対局・統計・持ち時間のハンディキャップ](docs/match.md)
- [NNUE の数値仕様と重みの入手方法](docs/nnue.md)
- [内部ベンチマーク](docs/micro.md)
- [回帰試験](tests/README.md)
- [実験結果と限界](docs/results-v4.md)
- [出典と変更点](NOTICE)、[ライセンス](LICENSE)

`src/` が本体、`tools/` が実験用、`tests/` が回帰試験、`results/` が実測記録。tests/features/ref.cc は公式 C++ との照合専用で、本体にはリンクしない。
