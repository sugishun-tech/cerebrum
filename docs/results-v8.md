# Cerebrum 0.8.0 検証記録

出発点は [0.7.0 のコミット 4651fa3](https://github.com/sugishun-tech/cerebrum/commit/4651fa3b5cf5886b57566531c11277cd17af1dbe)。[実測データ](../results/v8/) と [変更履歴](../CHANGELOG.md) を同梱した。

3 駒終盤の反復判定で勝ちを逃す例を修正し、唯一手の応答、重みの復号、合法手数の集計、棋譜表示で処理時間を短縮したため 0.8.0 とした。通常対局での棋力向上は未確認。Stockfish 19 を上回る目標も未達。次版の比較では 0.7.0 の対局記録も残して基準に使う。

## 対局

| Cerebrum | 相手 | 条件 | 勝 | 分 | 敗 | 得点率 | 記録 |
|---|---|---|---:|---:|---:|---:|---|
| 0.7.0 | Stockfish 19 | 7,000 ノード | 23 | 65 | 40 | 43.36% | [base.pgn](../results/v8/base.pgn) · [集計](../results/v8/base.json) |
| 0.8.0 | Stockfish 19 | 7,000 ノード | 23 | 65 | 40 | 43.36% | [fish.pgn](../results/v8/fish.pgn) · [集計](../results/v8/fish.json) |
| 0.8.0 | Stockfish 19 | 30,000 ノード | 3 | 51 | 10 | 44.53% | [deep.pgn](../results/v8/deep.pgn) · [集計](../results/v8/deep.json) |
| 0.7.0 | Stockfish 19 | 1 秒＋10 ms | 20 | 62 | 14 | 53.12% | [baseclock.pgn](../results/v8/baseclock.pgn) · [集計](../results/v8/baseclock.json) |
| 0.8.0 | Stockfish 19 | 1 秒＋10 ms | 4 | 75 | 17 | 43.23% | [clock.pgn](../results/v8/clock.pgn) · [集計](../results/v8/clock.json) |
| 0.7.0 | Stockfish 19 | 1 秒＋10 ms | 17 | 95 | 16 | 50.39% | [oldcheck.pgn](../results/v8/oldcheck.pgn) · [集計](../results/v8/oldcheck.json) |
| 0.8.0 | Stockfish 19 | 1 秒＋10 ms | 12 | 90 | 26 | 44.53% | [newcheck.pgn](../results/v8/newcheck.pgn) · [集計](../results/v8/newcheck.json) |
| 0.7.0 | Stockfish 19 | 1 秒＋10 ms | 37 | 204 | 47 | 48.26% | [oldfinal.pgn](../results/v8/oldfinal.pgn) · [集計](../results/v8/oldfinal.json) |
| 0.8.0 | Stockfish 19 | 1 秒＋10 ms | 35 | 206 | 47 | 47.92% | [newfinal.pgn](../results/v8/newfinal.pgn) · [集計](../results/v8/newfinal.json) |
| 0.8.0 | 0.7.0 | 1 秒＋10 ms | 22 | 149 | 21 | 50.26% | [duel.pgn](../results/v8/duel.pgn) · [集計](../results/v8/duel.json) |

Cerebrum は両版とも GCC 14.2 の `make native`。Debian 13、AMD EPYC 9V74 の仮想環境。対戦相手は [公式 Stockfish 19](https://github.com/official-stockfish/Stockfish/releases/tag/sf_19) の Linux x86-64 universal 版。実行ファイルの SHA-256 は `0f83d24cc46d2c66c60f16001af5444873bc112b7d028594513426894c12da19`。各 JSON に実行ファイルと局面集のハッシュを記録した。NNUE は [検証用ハッシュ](../network.sha256) に一致する重みを使用。各エンジン 1 スレッド、Hash 16 MiB、先読み・定跡・外部終盤表・棋力制限なし。プロセスを再利用し、各局の開始時に `ucinewgame`。同じ開始局面で先後を交替、上限 512 半手。得点率は勝ち 1、引き分け 0.5、負け 0 とした平均。

- 7,000 ノードの 128 局は、旧版と新版で全局の全着手が一致した。2 組を独立した 256 局として数えない。30,000 ノードの試験は別の開始局面を含み、ノード数の効果だけを測ってはいない。
- 1 秒＋毎手 10 ms の対 Stockfish 戦は [v4](../tools/openings-v4.txt) 全 256 開始局面を 48、64、144 局面に分割した。各組で両版の局面、先後、順序が一致。最初の 48 局面は別の時間帯に実行し、後の 2 組は両版を同時に実行した。最初の成績を見てから標本を追加した。CPU 負荷、OS のスケジューリング、ミリ秒単位の時間計測の影響がある。固定ノード戦や直対と合算して Elo を推定しない。
- 0.7.0 との直接対局は 50.26%。開始局面のペアを単位とした対局ツールの保守的な 95% 区間は 36.65–63.85%。この差で優劣も同等性も確定できない。

短時間の対 Stockfish 戦は 512 局ずつで 0.7.0 が 74 勝 361 分 77 敗（49.71%）、0.8.0 が 51 勝 371 分 90 敗（46.19%）。新版の成績が低い。各開始局面の先後 2 局の平均得点を取り、新版から旧版を引いた差の平均は −3.52 ポイント。256 局面が独立だと仮定して平均 ± 1.96 × 標本標準偏差 / √局面数で計算すると −6.60 ～ −0.43 ポイント。両版を同時に走らせた 208 局面だけでは −2.04 ポイント（−5.45 ～ +1.36）。試験を後から追加したため、どちらも参考値。短時間での棋力低下の可能性を残す。

[着手と時計の変更の照合](../results/v8/clock-review.csv) では全 512 局で新旧の棋譜が分かれた。511 局は、最初の違いが現れるまでに Cerebrum 側で唯一手が出ていない。新版が負けて代案を検出した 82 局中 80 局でも、分岐候補の前に唯一手はなかった。唯一手で探索を早く終える変更だけではこの差を説明できない。各手の消費時間は今回の棋譜に保存されていない。次回は各手の残り時間、ノード数、最終反復の状態を保存し、同一 CPU で両版の実行順を交互にする。

## 勝敗を分けた局面

[対局と解析の照合](../results/v8/qa/audit.log) で全 1,536 局の合法性と結果を確認した。反則手、時間切れ、エンジン障害はいずれも 0 件。決着した 474 局の全件を対象に、指定した開始手順より後の敗者側の着手を Stockfish 19 で順に調べた。各 6,000 ノードで評価が動いた候補を最大 4 件選び、置換表を消して自由探索、本譜手、代案を各 90,000 ノード上限で再検討。評価値 cp を tanh(cp / 130) に変換して、すでに大差があるときの変動を小さく扱った。432 局でより評価の高い手を検出し、42 局では検出できなかった。各局の記録は同名の `*-turns.csv` にある。評価には同じ Stockfish 19 を使っており、この方法だけで敗因を一手に断定できない。

[7,000 ノード戦の再検討](../results/v8/fish-recheck.csv) では、候補がある 60 局の本譜手、代案、実際の応手を各 200,000 ノード上限で調べた。下の評価値は手を選ぶ側から見たセンチポーンで、プラスがその側の優勢。番号は [fish.pgn](../results/v8/fish.pgn) の先頭を 1 とする。

| 局 | Cerebrum | 検出した手と代案 | 実戦で起きたこと |
|---|---|---|---|
| 5 | 黒・負 | 16...h6 −497、16...f5 −67 | 白の 17.Nxd5! exd5 18.Nxd7 で黒の守りが崩れた。深さ 9 の時点では単に 17.Nxd7 を想定。深さ 10 で評価が下がり、再探索が完了する前に予算を使い切った。 |
| 96 | 白・負 | 41.Qxe5 −858、41.Rd7 0 | ポーンを取ると 41...Qd1+ 42.Kh2 Bd6 でクイーンがキングにピンされる。43.Nf3 Bxe5+。Rd7 なら 41...e4 に 42.Nf7+ から連続王手の読みがある。 |
| 94 | 白・勝 | 黒 22...Nxg4 −303、22...Nd7 +10 | 23.f5 で黒クイーンを攻め、23...Qxf5 24.Qxg4 Qxg4 25.hxg4 と交換。白がナイトを取って駒得を残した。 |
| 124 | 黒・勝 | 白 38.Ra7 −595、38.Rbe7 0 | 38...Rc8 39.Ra8 Bc2+ 40.Kxd2 Be4+。d ポーンを取らせて王手を続け、41.Ke3 Bxa8 でルークを取った。 |

[反復深化の記録](../results/v8/iterations.csv) と [実戦手順の再探索](../results/v8/fish-replay.csv) を対応付けた。代案のある 38 敗はそれまでの探索も再現すると全件で同じ手を指した。最後の出力は上限値だけが分かるもの 17、下限値だけが分かるもの 4、両側の制約なし 17。第 5 局のように前の反復より評価が落ちたときの再探索が課題の一つ。第 96 局のように評価範囲内で読みを終えても見落とす例もある。

同じ 38 局面を、対局履歴を保持しつつ置換表と探索履歴を毎回消して [読み直した](../results/v8/depths.csv)。Stockfish の代案との一致は 7,000 ノードで 12 件、35,000 で 29 件、140,000 で 28 件。深く読むだけで常に解決するとは限らない。代案との一致は勝敗の測定に使っていない。

## 探索の判断

反復深化と αβ 探索を維持する。今回の主な失敗は評価が急落したときの再探索の遅れ、短い戦術の読み落とし、置換表や履歴による探索順の違いに分解できる。探索方式を全面変更した版との直接比較は行っていない。まず再探索に使う予算と代替候補の選び方を独立に検証する方が、失敗の原因と改善幅を測りやすい。

[試験用差分と全成績](../results/v8/dev/) は配布エンジンのビルドから切り離してある。v2 から同じ 96 開始局面を取り出し、1 手 3,000 ノード、各 192 局、旧版を対戦相手とした。表は候補側。複数案から最高得点を選んだ影響があるため、順位は探索的な比較に限る。

| 番号 | 変更 | 勝 | 分 | 敗 | 得点率 |
|---|---|---:|---:|---:|---:|
| 1 | 静止探索の入口で王手とクイーン取りを兼ねるナイトの手を追加 | 54 | 87 | 51 | 50.78% |
| 2 | 静的評価の変化を履歴に加える倍率を固定 | 53 | 97 | 42 | 52.86% |
| 3 | 静的評価が β 以上のときの改善判定を外す | 32 | 88 | 72 | 39.58% |
| 4 | 3 半手前との組み合わせを履歴に追加 | 51 | 95 | 46 | 51.30% |
| 5 | 履歴の良い静かな手の深さ削減を緩和 | 61 | 77 | 54 | 51.82% |
| 6 | 静止探索の非主要変化で後続の静かな王手回避を省く | 62 | 74 | 56 | 51.56% |
| 7 | 直近 2 手による静的評価の誤差補正 | 55 | 92 | 45 | 52.60% |
| 8 | ポーン構造別の着手履歴 | 53 | 83 | 56 | 49.22% |
| 9 | 評価の急落時に一度だけ浅く再探索 | 56 | 83 | 53 | 50.78% |
| 10 | 急落時に下側の評価範囲を 4 倍に広げる | 58 | 85 | 49 | 52.34% |
| 11 | 第 1 候補が α 以下のとき後続の探索を浅くする | 47 | 89 | 56 | 47.66% |
| 12 | クイーンを取られた直後にもナイトの両取りを探索 | 52 | 86 | 54 | 49.48% |
| 13 | クイーン捨てで敵のクイーンをナイトの両取りに誘導する手を探索 | 45 | 95 | 52 | 48.18% |

最高の案 2 も開始局面ごとの符号反転による片側検定で p = 0.156（多重比較補正前）。案 9、10、11 は先の上限値で止まった 17 敗でそれぞれ 7、9、6 件が代案に変わったが、探索履歴も変わるため当該局面だけの効果を特定できない。

案 13 は [前回](results-v7.md) の第 35 局を掘り下げたもの。下の条件で 26...Nxd5? 27.Qxd5+ Qxd5 28.Ne7+ Kh8 29.Nxd5 まで読み、評価が −52 から −521 に変わった。しかし別の v3 で 128 ペア、5,500 ノードでも 63 勝 126 分 67 敗（49.22%）。13 案の試験 2,496 局と追加 256 局の結果から、探索の既定値は維持した。

```text
position fen 5rk1/2R3bp/pBNp1n2/1p1P1q2/4pp2/5P2/PP4PP/3Q2K1 b - - 1 26
go depth 1 searchmoves f6d5
```

次の試験では上限値を返した局面と通常の局面を分け、同じ探索履歴から別候補を確かめる時間を測る。候補の選別には v2、採否には新しい未使用局面を用意し、局面数と打ち切り条件を事前に決める。今回の v4 全体は今後の回帰用に回す。

## 反復で勝ちを逃す終盤

[試験局面と全着手](../results/v8/draws.csv) の各行に開始 FEN と履歴を保存した。次の例は白番で、盤面の FEN だけを入力すると再現できない。

```text
position fen 8/8/4KP2/8/8/2k5/8/8 w - - 0 1 moves e6f7 c3c4 f7e6 c4c3 e6f7 c3c4
go depth 4
```

旧版は Ke6 に 10 手詰みを表示したが、黒は Kc3 で同じ局面が 3 回現れることを理由に引き分けを申告できる。新版は Kg6 を選んで 11 手詰みを表示した。内蔵の 3 駒表と外部 Syzygy のルート判定に、相手の次の一手で反復を申告できる場合の検査を加えた。

[生成器](../tests/draw_replies.py) は、4 半手の往復後にもう 2 半手進め、反復を許す手と勝ちを維持する手がともに存在する局面を抽出する。両版のエンジンに外部表は設定せず、判定側で python-chess の反復判定と Syzygy WDL を使った。各 2,048 局面で相手に即時の引き分けを許した件数は KQvK で 2 → 0、KRvK で 4 → 0、KPK で 12 → 0。新版は 6,144 件で勝ちの WDL を維持した。意図的に難点を選んだ試験であり、通常対局での発生率や将来のすべての反復を保証する数字ではない。

## 速度

[固定ノードと perft](../results/v8/nodes.csv)、[固定時間](../results/v8/speed.csv) の A は新版、B は旧版、C は Stockfish 19。各局面で実行順を循環させ、1 論理 CPU に固定し、1 スレッド・Hash 16 MiB で順に起動済みのエンジンを測定。別の CPU では他の試験も実行した。単位は外部から測った経過秒あたりのノード数の中央値。

| 条件 | 0.7.0 | 0.8.0 | Stockfish 19 |
|---|---:|---:|---:|
| 150,000 ノード、20 局面 × 6 回 | 492,102 | 498,087 | 550,398 |
| 250 ms、12 局面 × 3 回 | 458,198 | 492,944 | 562,487 |
| 初期配置 perft 6、6 回 | 214,879,176 | 330,276,982 | 105,700,149 |

固定ノードで新旧の最善手と深さは全 120 組一致。各組で経過時間から計算した新版 / 旧版の NPS 比の中央値は 1.018、プロセス CPU 時間で 1.020。新版が速い組は 66/120。通常探索の差は小さく、他環境での再現や Stockfish を超える速度を主張できない。エンジン間でノードの数え方にも違いがある。

- `perft 6` の葉数は全版 119,060,324。新版は王手、ピン、成り候補、アンパッサンのない場合に最終段の手数を直接数える。キングの移動とキャスリングは個別に検査。約 54% の向上は列挙試験に限られる。
- [対局時計での応答](../results/v8/choices.csv) は旧版対 Stockfish の 128 局から、指定手順の後で初めて合法手が一つになった局面と、複数の合法手がある詰み直前の局面を抽出。毎回ハッシュを消し、双方 1 秒＋10 ms で `go` から `bestmove` までを測った。唯一手 79 件で中央値 3.048 → 0.108 ms（2,221 → 2 ノード）、1 手詰み 63 件で 3.740 → 0.195 ms（8,092 → 45 ノード）。両版とも全問正解。初回反復で止めるため、唯一手の応答に付く評価値と読み筋は浅い。解析時は深さ、時間、ノード数などを明示できる。
- [重みの復号](../results/v8/leb.csv) は最大ブロックの 23,068,672 個の値を参照処理と照合。20 回ずつ順序を交替した CPU 時間の中央値で SSSE3 18.65 ms、AVX-512 VBMI2 8.10 ms。非対応 CPU は従来処理を使う。[起動から UCI 準備完了まで](../results/v8/resources.csv) は各 4 回で 58.39 → 51.30 ms。復号時間だけを短縮率として起動全体に当てはめない。
- [NNUE 更新処理の候補](../results/v8/dev/nnue-screen.csv) では非ゼロ群の圧縮に初回 7.6% の差が出たが、CPU 時間で 80 組を再測定すると 0.1% だった。先読み、キャッシュの参照範囲・ポーンへの重み、PGO の試験記録も保存し、通常のビルドには採用しなかった。
- [棋譜表](../results/v8/qa/history8.log) は過去の 341 半手の棋譜を前後させ、各移動で全手順を作り直す処理を削減。旧・新・新・旧の順を 2 回繰り返した各実行の中央値をさらに集計し、1 半手 277.2 → 59.6 µs。Qt の画面描画とスクロールは含まない。PGN の大会名、対局者、日付などを保持し、再開後に手順を変更した場合の扱いを [盤の説明](../gui/README.md) に記した。

## 回帰試験

[試験ログ](../results/v8/qa/) と [個別の実行方法](../tests/README.md) を参照。

- 汎用版 `make test`、16 ビット着手候補 486,670,336 件、最終段の手数 165,056 件、静的交換評価 157,630 件、NNUE 差分キャッシュ 13,920 件を検査。3 駒表、置換表、時間管理の単体試験も通過。
- native 版の標準チェスと Chess960 全初期配置を含む 1,072 件で初手ごとの葉数を照合。Stockfish 19 と照合した静的評価は追加試験の 8,594 件で不一致 0。実物の Syzygy 表でも 6,235 件の WDL と DTZ が一致した。
- ASan＋UBSan では UCI、盤面、探索、時計、定跡を検査。TSan では UCI、時計を検査。初回、明示的な深さと実時計を同時指定した試験が計測負荷で時間上限に達したため、両方の制限を確認できるようテストの時計をノード換算に変更し、再実行した。ASan のリーク検出は無効。故意に壊した終盤表の拒否は期待する診断。
- Qt で両エンジンとの対局、先後交替、棋譜の分岐、PGN、停止・終了を検査。初期試験で終了時の Stockfish プロセス警告が一度出たが、再試験では再現しなかった。今回の 1,536 局を再読込し、全手順から生成した PGN との一致と大会情報の往復を検査した。
- エンジン単体と盤付きの Debian パッケージを生成し、SHA-256、版番号、両者の実行ファイル、変更履歴と GUI ソースを照合した。ソース ZIP にはバイナリや NNUE の重みを含めていない。

## 再現するには

ソースのルートで実行。比較元も同じホスト上で `make native` しておく。`OLD`、`SF`、`TB` は実際の場所に置き換える。重みの入手は [NNUE](nnue.md)、GUI の依存関係は [盤の説明](../gui/README.md) を参照。作業用ディレクトリを分け、同梱記録は上書きしない。

```bash
export PYTHONPATH="$PWD/gui"
OLD=/path/to/0.7.0/cerebrum-native
SF=/path/to/stockfish-19
TB=/path/to/syzygy
NEW=./cerebrum-native
D=results/v8
OUT=$(mktemp -d)
make -j4 native
make -j4 test
python3 tests/check.py "$NEW" --reference "$SF" --strict-options --all960 --random 100 --stress 30 --fuzz 100
python3 tests/nnue.py "$NEW" "$SF" --random 4000 --all960 --final
python3 tests/board.py "$NEW" --full
python3 tests/uci_limits.py "$NEW" --full
python3 tests/draw_replies.py "$OLD" "$NEW" "$TB" --count 2048 > "$OUT/draws.csv"
python3 tools/check_matches.py "$D"
python3 tools/check_turns.py "$D"
python3 tools/clock_review.py "$D" > "$OUT/clock-review.csv"
python3 tools/screen_stats.py "$D"/dev/t*.csv "$D"/dev/confirm13.csv
/usr/bin/python3 gui/test_pgn.py "$D" > "$OUT/pgn.csv"
/usr/bin/python3 gui/test_history.py
```

速度測定は CPU 7 を使用できる論理 CPU に置き換える。`bench-leb` は対応 CPU 以外で終了コード 77 を返す。

```bash
taskset -c 7 python3 tools/compare.py "$NEW" "$OLD" --third "$SF" --positions 20 --nodes 150000 --repeats 6 --perft 6 --cpu > "$OUT/nodes.csv"
taskset -c 7 python3 tools/compare.py "$NEW" "$OLD" --third "$SF" --positions 12 --ms 250 --repeats 3 --perft 0 --cpu > "$OUT/speed.csv"
python3 tools/clock_choices.py "$D/base.pgn" "$OLD" "$NEW" > "$OUT/choices.csv"
python3 tools/resources.py "$NEW" "$OLD" > "$OUT/resources.csv"
sha256sum -c network.sha256
cc -std=c17 -O3 -D_GNU_SOURCE -DIS_64BIT -DUSE_SSE2 -DNNUE -pthread \
   -ffunction-sections -Wl,--gc-sections tools/bench_leb.c -o build/bench-leb
./build/bench-leb > "$OUT/leb.csv"
```

以下は対局と再解析の例。各 JSON の `settings` に対局条件がある。7,000 ノード戦は seed 81722、30,000 は 84142。時間制は順に v4・83001・96 局、holdout.txt・84307・128 局、remainder.txt・85150・288 局。直対は v4・83123・192 局。時間制は `--nodes 7000` の代わりに `--tc 1+0.01` を指定する。

```bash
python3 tools/match.py --engine "$NEW" --baseline "$SF" --nodes 7000 \
  --threads 1 --hash 16 --suite v4 --pairs-unique --seed 81722 \
  --games 128 --jobs 2 --reuse-processes --out "$OUT/fish"
python3 tools/postmortem.py "$SF" "$D/fish.pgn" --jobs 2 > "$OUT/fish-turns.csv"
python3 tools/postmortem.py "$NEW" "$D/fish.pgn" --replay "$D/fish-turns.csv" > "$OUT/replay.csv"
python3 tools/recheck.py "$SF" "$D/fish.pgn" "$D/fish-turns.csv" > "$OUT/recheck.csv"
python3 tools/turn_depths.py "$NEW" "$D/fish.pgn" "$D/fish-turns.csv" > "$OUT/depths.csv"
python3 tools/trace_turns.py "$D/base.pgn" "$D/base-turns.csv" "$OLD" > "$OUT/iterations.csv"
```

探索候補は、変更のない 0.7.0 の別コピーに毎回一つだけ `patch -p1` で適用し、`make clean && make -j4 native`。1–8 は `lab.patch`、9–12 は `rescue.patch` を使い、実行時に環境変数 `TRIAL` で番号を選ぶ。13 は `fork.patch` のみ。以下のパスはそれぞれ対応する差分を当てた実行ファイルに置き換える。速度用の `cache.patch` は 0.7.0 に単独適用し、`SPAN` と `WEIGHT` にファイル名 `cache-4-2.csv` なら 4 と 2 を指定した。

```bash
TRIAL=10 python3 tools/screen.py /path/to/rescue/cerebrum-native "$OLD" \
  --pairs 96 --nodes 3000 --suite v2 --seed 80035 --jobs 1 > "$OUT/t10.csv"
python3 tools/screen.py /path/to/fork/cerebrum-native "$OLD" \
  --pairs 128 --nodes 5500 --suite v3 --seed 815104 --jobs 4 > "$OUT/confirm13.csv"
```
