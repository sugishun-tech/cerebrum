# エンジンとチェス盤の回帰試験

[ビルドに必要なパッケージ](../docs/guide.md) と Python 3.11 以上を用意し、ソースのルートで実行する。同梱の `gui/chess` を使えば Python パッケージの追加インストールは不要。

```sh
export PYTHONPATH="$PWD/gui"
make -j4 test
```

`make test` は汎用版 `./cerebrum` をビルドし、`make test-core`、Python の試験、`config.toml` の検証を実行する。どちらのターゲットも `check-net` で NNUE の重みを照合する。初回に自動取得できない場合は [重みの復元方法](../docs/nnue.md) を参照。以下の検査は個別にも実行できる。

## C の単体試験

`make test-core` は各試験を `build/` に生成して実行する。`board.py --corpus` による局面生成に Python を使う。表にある件数は [0.8.0 の実行記録](../results/v8/qa/test.log) に基づく。

| 試験 | 検査内容 |
|---|---|
| [nnue_cache.c](nnue_cache.c) | 兄弟局面への分岐、評価を省いた手、巻き戻し、キャッシュの世代変更を含む 13,920 局面で、両視点の累積値・PSQT と評価値を毎回の全再計算と照合 |
| [nnue_leb.c](nnue_leb.c) | 符号付き 16 ビットの全値、2 バイトの全組、範囲外、打ち切り、境界をまたぐ符号や末尾を含む 24 個の大きなブロックの復号 |
| [clock.c](clock.c) | 長い持ち時間と加算、ノード時計への変換、繰り越し、高倍率の時間配分。探索を行わずに 32 ビットを超える予算を確認 |
| [exchange.c](exchange.c) | 合法な取り返しを再生成して 157,630 手の静的交換評価（SEE）を照合。取り返しで生じるピンや開き王手、キャスリングの王手、駒取りと静かな手の分類、ヌルムーブ時の半手数 99 の維持も確認 |
| [move_validity.c](move_validity.c) | 通常チェスと Chess960 の局面で 16 ビットの着手候補を列挙し、合法手生成と照合 |
| [tt.c](tt.c) | 置換表の並列読み書きと、取り出した項目の整合性 |
| [kxk.c](kxk.c)・[kpk.c](kpk.c) | KQvK、KRvK、KPK の合法配置で最善応手や 50 手ルールの境界を検査 |

SEE の照合側では価値の低い駒から取り返し、同じ種類なら元のマス番号が小さい駒を選び、取り返しでの成りはクイーンに固定する。途中で交換をやめる選択は許す。全合法手を使う対局の最善応手は判定しない。

## UCI 経由の試験

`make test` は [check.py](check.py)、[state.py](state.py) のほか、次の試験を実行する。

- [protocol.py](protocol.py) は反復履歴、探索中の入力、ponder、終了時の応答を確認する。0.6.0 では、直前の 1 手から生じ得ない両王手やアンパッサン欄と矛盾する FEN など 12 件を拒否して直前の盤面を保持し、合法な王手 6 件を受理することも調べる。
- [search.py](search.py) は単一スレッドのノード上限、ステイルメイト、成り、3 駒終盤、MultiPV を調べる。クイーン捨てからの詰みと、王手でクイーンも狙うナイトの両取りは、初手を指定して読み筋を検査する。元の局面と白黒を入れ替えた局面の両方を使う。さらに勝局・敗局から選んだ 9 局面で、初手を指定せずに攻めと受けの手を検査する。8 ノードで 12 局面の即詰みと、候補手の限定も確認する。
- [board.py](board.py) は Chess960 のキャスリング経路、応手、権利別のキー、半手数、戦力不足を検査する。合成した Syzygy ファイルで、DTZ の読み込みに失敗しても WDL を両色から使えることを調べる。ここでは外部の終盤表を必要としない。
- [uci_limits.py](uci_limits.py) は停止・待機、ノード時計、UCI の指し手解釈を確認する。[polybook.py](polybook.py) は Polyglot 定跡、[kpk_uci.py](kpk_uci.py) は KPK の手数条件と成りを経る読み筋を検査する。
- [gui.py](gui.py) は Python の UCI クライアントから先読みや候補手を検査する。[config.py](config.py) は係数の上下限、設定ファイル、拡張 UCI、重みの読み替えなど、[test_tune.py](test_tune.py) は調整ツールを検査する。

詳しく検査する場合は、次を個別に実行する。最後の行は比較用の旧版を用意した場合に棋譜再生の時間を測る。

```sh
make -j4 native
python3 tests/board.py ./cerebrum-native --full
python3 tests/uci_limits.py ./cerebrum-native --full
python3 tests/state.py ./cerebrum-native --all960 --random 100 --malformed 1000
python3 tests/uci_limits.py ./cerebrum-native --compare /path/to/old-engine
```

## Stockfish との照合

[公式 Stockfish 19](https://github.com/official-stockfish/Stockfish/releases/tag/sf_19) の実行ファイルを別途用意する。`make verify` は汎用版で `check.py` と `nnue.py` を実行する。全 Chess960 初期配置、UCI オプションの厳密な比較、最終静的評価の照合を含む。下 2 行は追加のランダム検査を含む個別実行例。

```sh
SF=/path/to/stockfish
make verify SF="$SF"
python3 tests/check.py ./cerebrum --reference "$SF" --strict-options --all960 --random 100 --stress 30 --fuzz 100
python3 tests/nnue.py ./cerebrum "$SF" --random 128 --all960 --final
```

## 外部 Syzygy 表との照合

手元にある表に対応する検査を選ぶ。`syzygy.py` は UCI の `d` が返す WDL と DTZ を Python の参照値と比べる。先頭の検査には KQvK の `.rtbw` と `.rtbz` を用意する。`--random N` はポーンからクイーンまで 5 種類の各駒につき N 回配置を生成し、有効な局面を検査する。5 種類すべての 3 駒表が必要。後半の 3 行はビルド時に生成した表との照合用。

```sh
TB=/path/to/syzygy
python3 tests/syzygy.py ./cerebrum "$TB"
python3 tests/syzygy.py ./cerebrum "$TB" --random 1000
python3 tests/kpk_syzygy.py "$TB"
python3 tests/kxk_syzygy.py "$TB"
python3 tests/kxk_syzygy.py "$TB" --rook
```

## チェス盤の操作とエンジン制御

`make test` に含まれる UCI クライアント検査とは別に、PyQt5 と QtSvg が使える Debian のシステム Python で実行する。制御側ではエンジンが局面を拒否した後の応答破棄、GUI 側では PGN の結果・引き分け申告・黒番開始・分岐時の表示を含む。GUI の検査は画面なしで実行できる。

```sh
/usr/bin/python3 gui/test_engine.py "$SF" ./cerebrum
/usr/bin/python3 gui/test_gui.py ./cerebrum "$SF"
```

## 局面集と対局記録

[対局条件](../docs/match.md) に従い、開発用の v2 と検証用の v3・v4 を個別に検査する。`check_matches.py` は指定ディレクトリ直下の PGN を再生し、先後交替、合法性、終局理由、CSV・JSON の得点と件数を照合する。時計や探索を再実行する手順は [0.8.0 の検証報告](../docs/results-v8.md) を参照。

```sh
python3 tools/generate_openings.py
python3 tools/generate_openings.py --fresh
python3 tools/generate_openings.py --v4
python3 tools/check_matches.py results/v8
python3 tools/check_turns.py results/v8
python3 tools/screen_stats.py results/v8/dev/t*.csv results/v8/dev/confirm13.csv
```

過去の対局の検査には引数を `results/v4`、`results/v5`、`results/release`、`results/v6`、`results/v7` に変える。0.5.0 の試作版と最終版では `python3 tools/check_turns.py results/v5` と `python3 tools/check_turns.py results/release` で読み筋、手番、得点も照合できる。

## check.py

- 初期配置の深さ 5 で 4,865,609、Kiwipete の深さ 4 で 4,085,603 になることを調べる。
- 12 個の固定局面で深さ 3 の各初手ごとの葉数を Python の合法手生成と照合する。アンパッサンによる王手、ピンされたポーン、成り、Chess960 のキングとルークの入れ替えなどを含む。
- `--random N` で標準チェスと Chess960 を交互に N 局面生成し、深さ 2 の各初手ごとの葉数を照合する。既定は 24。さらに `--all960` で 960 初期配置すべてを深さ 2 で照合する。
- `--reference` があれば同じ試験局面で参照エンジンの各初手ごとの葉数も照合し、UCI オプションの差を一覧にする。`--strict-options` でオプション名、型、既定値、範囲の相違を失敗として扱う。オプションの列挙順とエンジン名を除く。オプション宣言の一致だけで各設定の意味や棋力の一致は判定できない。
- ルーク、アンパッサン、ナイトへの限定成りによる各 1 手詰、浮いたクイーンの捕獲、詰み・ステイルメイト時の応答を調べる。
- 100 および 150 ハーフムーブ到達時と同一局面の 3 回目の出現時に、限定して読ませた 1 手の評価値が 0 付近になることを調べる。50 手規則と 75 手規則の裁定の違いは判定できない。実際の対局での引き分け宣言・自動裁定は GUI や対局管理側の処理に依存する。
- nodestime 有効時に深さ指定を維持し、movetime をノード数に換算すること、ピンされたポーンが残るステイルメイトを深さ1で検出することを確認する。
- MultiPV の各候補の合法性、表示対応時の WDL の合計値、探索ノード数指定、時間指定、候補手制限、Chess960 の特殊なキャスリングとその後の応手を調べる。
- `--stress N` は探索中の isready と stop または ponderhit を組み合わせて N 回実行する。4 回ごとにスレッド数とハッシュ容量を変更する。
- `--fuzz N` は合法な対局履歴からランダムに N 件のコマンド列を生成する。FEN と指し手履歴の両形式を使い、初手ごとの葉数、探索候補制限、PV の合法性を調べる。既定は 0。壊れた入力を与える試験は含まない。

## nnue.py

`eval` の手番側の整数値を Stockfish 19 と照合する。初期配置、Chess960、駒数を変えた局面、ランダムな対局から選ぶ。王手中の局面は参照側が数値を返さないため省く。8 種類の駒数区分を網羅し、履歴がある場合は最終 FEN と初期 FEN ＋指し手履歴の両方を比較する。`--final` で白側の丸め後の最終静的評価も照合できる。探索中の差分キャッシュや最善手の一致はこの試験の対象外。

## 0.8.0 の追加試験

- [draw_replies.py](draw_replies.py) は、相手が次に反復を申告できる手と勝ちを維持する手を含む 3 駒局面を選び、外部の WDL 表と照合する。対局履歴を必ず渡す。[protocol.py](protocol.py) と [board.py](board.py) に外部ファイル不要の回帰例もある。
- [move_validity.c](move_validity.c) は最終段の高速な手数計算を通常の合法手リストと比較する。[nnue_leb.c](nnue_leb.c) は 32 通りの開始位置で復号の境界を検査する。
- [uci_limits.py](uci_limits.py) は唯一手、1 手詰み、明示的な探索上限、先読み中の課金、ハッシュ消去の影響を確認する。[polybook.py](polybook.py) はピンされたポーンがある場合の定跡キーを含む。
- [test_history.py](../gui/test_history.py) は前進、後退、分岐を含む棋譜表と全手順を照合する。[clock_review.py](../tools/clock_review.py) は新旧の実戦で最初に着手が異なる時点、最初の唯一手、敗戦の分岐候補を半手単位で記録する。該当なしは 0。
- [再現手順と測定条件](../docs/results-v8.md) に比較対象、必要なファイル、実行例をまとめた。

## 0.7.0 の追加試験

- [test_match.py](test_match.py) は、対局プロセスを使い回す場合の初期化・回収・障害時の再起動を調べる。
- [protocol.py](protocol.py) は途中まで同じ指し手を含む入力、反復履歴をまたぐ手順の追加、途中での分岐、不正な末尾、Chess960 設定切替を含む。
- [mate_test.py](../tools/mate_test.py) は各対局の最終手直前の FEN を読み直し、1・8・32・128 ノードで選んだ手で詰むかを python-chess で判定する。棋譜と異なる詰みも正解。
- [test_pgn.py](../gui/test_pgn.py) は棋譜文字列の生成時間を測り、バイト単位の一致と読み直し後の局面を調べる。

## state.py

Cerebrum 専用。局面を FEN から作る場合と手順から作る場合で `d` の返す盤面・手番・キャスリング権・アンパッサン権・手数と Zobrist キーが一致するかを調べる。`go perft`、`flip` 2 回、通常探索の前後にも照合する。キーは Cerebrum 内で比較する。外部エンジンのキーとの一致は条件に含めない。`--malformed N` で N 件のランダムな不正 FEN を生成する。無効な探索パラメータやオプションを含め、誤入力後の復帰、無限探索中の標準入力 EOF も検査する。

## 再現と診断

`check.py`、`nnue.py`、`state.py` は `--seed` で乱数種を変更できる。既定は 2026。手の列挙順が影響するため、再現には同じ Python と chess のバージョンを使う。`--timeout` は 1 応答の上限秒数で既定は 20。サニタイザ利用時などに延長できる。実行ファイルや標準出力の異常、照合の不一致、タイムアウト時は非 0 終了となる。既定の正常終了時は末尾に PASS を出力する。

```sh
make asan
UBSAN_OPTIONS=halt_on_error=1 python3 tests/check.py ./cerebrum-asan --timeout 90 --fuzz 100
```

実行環境が LeakSanitizer の処理に必要な ptrace を許さない場合は、コマンドの先頭に `ASAN_OPTIONS=detect_leaks=0` を加える。その場合はメモリリークを検証できない。
