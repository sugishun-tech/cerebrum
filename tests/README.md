# UCI・合法手・静的評価の回帰試験

プロジェクトのルートで実行する。Python の外部依存は `chess`。外部の参照エンジンは別途用意し、公式 Stockfish 19 の実行ファイルを指定する。実行ファイル名のみの場合は PATH を検索する。

```sh
python3 -m pip install chess
python3 tests/check.py ./cerebrum
python3 tests/state.py ./cerebrum --all960 --random 100 --malformed 1000
SF=/path/to/stockfish
python3 tests/check.py ./cerebrum --reference "$SF" --all960 --random 100 --stress 30 --fuzz 100
python3 tests/nnue.py ./cerebrum "$SF" --random 128 --all960
```

## 0.5.0 で追加した検査

```sh
export PYTHONPATH="$PWD/gui"
make -j4 test
make -j4 native
python3 tests/uci_limits.py ./cerebrum-native --full
python3 tests/board.py ./cerebrum-native --full
python3 tools/check_matches.py results/v5
python3 tools/check_matches.py results/release
python3 tools/check_turns.py results/v5
python3 tools/check_turns.py results/release
```

- `make test` で KPK の全合法配置と残り手数、交換評価、駒取りと非駒取りの分類、重みの復号、Polyglot 定跡、UCI 待機・探索制限を検証する。実戦で起きたクイーン捨てからの詰みと、反転した局面での防御も含む。
- `python3 tests/uci_limits.py ./cerebrum-native --compare /path/to/old-engine` で棋譜再生の時間を比較する。
- 外部の Syzygy 3 駒表がある場合は `python3 tests/kpk_syzygy.py /path/to/syzygy` と `python3 tests/kxk_syzygy.py /path/to/syzygy` を実行する。後者に `--rook` を足すと KRvK を検査できる。
- `check_turns.py` は保存した読み筋、手番、得点と棋譜の一致を調べる。エンジンの再実行手順は [検証報告](../docs/results-v5.md) に記載した。

## 0.4.0 で追加した検査

```sh
PYTHONPATH="$PWD/gui" make test
PYTHONPATH="$PWD/gui" python3 tests/board.py ./cerebrum --full
PYTHONPATH="$PWD/gui" python3 tools/check_matches.py results/v4
```

同梱の `gui/chess` を PYTHONPATH に加えると、外部の chess パッケージなしで実行できる。

- `make test-core` は置換表の書き込み競合、KQvK・KRvK 全合法配置の最善応手と 50 手ルール、通常・Chess960 の局面で 16 ビット着手表現の全候補を検査する。`make test` に含まれる。
- `board.py` は Chess960 のキャスリングでキングとルークが通るマス、応手、権利別のキー、半手数と戦力不足を検査する。`--full` で 3,954 局面を使う。
- `search.py` は単一スレッドのノード制限、ステイルメイト、三駒終盤と MultiPV の合法性を調べる。
- `protocol.py` は不正な入力で局面や反復履歴が変わらないこと、探索中の入力、ponder、終了時の応答を調べる。
- `python3 tests/kxk_syzygy.py /path/to/tables` は生成済みの表と外部 Syzygy を照合する。KQvK の rtbw と rtbz を用意する。KRvK の表を照合するときは `--rook` を追加する。
- `tools/check_matches.py` は各 PGN を再生し、先後交代、合法性、終局理由、CSV・JSON の得点と件数を確認する。時計そのものの再現はできない。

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

## state.py

Cerebrum 専用。局面を FEN から作る場合と手順から作る場合で `d` の返す盤面・手番・キャスリング権・アンパッサン権・手数と Zobrist キーが一致するかを調べる。`go perft`、`flip` 2 回、通常探索の前後にも照合する。キーは Cerebrum 内で比較する。外部エンジンのキーとの一致は条件に含めない。`--malformed N` で N 件のランダムな不正 FEN を生成する。無効な探索パラメータやオプションを含め、誤入力後の復帰、無限探索中の標準入力 EOF も検査する。

## 再現と診断

各試験は `--seed` で乱数種を変更できる。既定は 2026。手の列挙順が影響するため、再現には同じ Python と chess のバージョンを使う。`--timeout` は 1 応答の上限秒数で既定は 20。サニタイザ利用時などに延長できる。実行ファイルや標準出力の異常、照合の不一致、タイムアウト時は非 0 終了となる。既定の正常終了時は末尾に PASS を出力する。

```sh
make asan
UBSAN_OPTIONS=halt_on_error=1 python3 tests/check.py ./cerebrum-asan --timeout 90 --fuzz 100
```

実行環境が LeakSanitizer の処理に必要な ptrace を許さない場合は、コマンドの先頭に `ASAN_OPTIONS=detect_leaks=0` を加える。その場合はメモリリークを検証できない。
