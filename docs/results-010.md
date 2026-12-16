> 0.1.0 公開時の記録。本文の results/ は今回の ZIP の results-010/ に相当する。現行版は [0.2.0 実測報告](results.md) を参照。

# Cerebrum 0.1.0 の検証報告

Stockfish 19 を上回るという目標は未達。初期局面の合法手列挙は速く、通常探索は遅い。静的評価が同じでも、探索する局面、探索深度、時間配分、指し手は異なる。

## 条件

Debian 13 x86-64 の仮想環境、AMD EPYC 9V74、利用可能な論理 CPU 9、GCC 14.2、Python 3.12、chess 2.0.0。比較対象は公式 [sf_19](https://github.com/official-stockfish/Stockfish/releases/tag/sf_19) の Linux x86-64 universal と Cerebrum の make native 版。Stockfish のソースと Cfish の識別子は NOTICE に記載。両者とも nn-1a298aa575a0.nnue、Hash 16 MiB、基本は各1スレッド、先読みなし、テーブルベースなし。A が Cerebrum、B が Stockfish。ZIP 付属の汎用バイナリと速度測定用の native ビルドは異なる。

| 対象 | SHA-256 |
|---|---|
| Stockfish 配布 tar.gz | 9defc0d4e55d49c65a6d042f3e571a39fcea499ade6dbe741b53b8c65e03611f |
| Stockfish 実行ファイル | 0f83d24cc46d2c66c60f16001af5444873bc112b7d028594513426894c12da19 |
| 測定した Cerebrum native | 95db963e53616ef3ffc9a63594b6f89ef46662fe319249e68c16f58239d8afe7 |
| 同梱 Cerebrum 汎用版 | 6665a71369ebb54915ca701a0a6d941e4cc3d6e9372f94b0f51e741ea6e5daad |

## 対局

1局面につき先後を交換。検証用20局面から復元抽出。得点率は（勝ち＋引き分けの半分）÷局数。Elo はこの条件での相対差。95%区間はペアの得点を単位とする保守的な KL 区間から変換したもの。固定局数で実施し、SPRT による途中打ち切りはしていない。

| 条件 | 異なる開始手順 | 勝 | 分 | 敗 | 得点率 | Elo差の推定値と95%区間 |
|---|---:|---:|---:|---:|---:|---|
| 1秒＋0.01秒 | 15 | 0 | 15 | 33 | 15.63% | −293 [−622, −61] |
| 10秒＋0.1秒 | 4 | 0 | 6 | 2 | 37.50% | −89 [−727, +416] |
| 1手6,000ノード指定 | 10 | 3 | 10 | 11 | 33.33% | −120 [−455, +158] |

対外80局に時間切れ、不正着手、クラッシュなし。固定ノードでは停止判定の粒度とノード定義が異なり、同一時間での性能を示さない。超短時間の対局は仮想環境の負荷と通信時間にも左右される。複数の対局とテストが並行した。局面数が少なく、長い時間での実力差や汎用のレーティングは推定できない。60秒＋0.6秒以上の対局、時間を短縮した側の優位、+30 Elo は未検証。各条件の CSV、PGN、JSON は results の blitz、rapid、nodes に対応する。ファイル名は実験用の識別子。

## 速度

初期局面の Perft 6 は双方 119,060,324 葉。各4回。探索は検証用先頭8局面に対して各4回、1回350ミリ秒。1論理CPUに固定、実行順を交替し、局面間で ucinewgame。go 送信から応答までの実時間で割った中央値。探索ノード数は最終 info 行の値を使った。スケジューラや最後の報告タイミングの影響がある。

| 指標 | Cerebrum | Stockfish 19 | 比 |
|---|---:|---:|---:|
| Perft 葉/秒 | 300,939,719 | 199,061,549 | 1.51 |
| 探索ノード/秒 | 459,603 | 957,904 | 0.48 |
| 起動から設定反映までの中央値、ms | 246.15 | 364.66 | 0.68 |
| 初期局面400ms探索後の VmHWM 中央値、KiB | 236,872 | 324,414 | 0.73 |

起動と最大常駐メモリは順序交替で各4回、OS のページキャッシュは初期化していない。VmHWM はプロセス内の最大常駐集合で、ヒープ単体とは異なる。results/resources.csv 参照。

別測定では先頭4局面を各2回、CPU 固定を外した。results/scale-* の1秒当たり探索ノード数の中央値は次の通り。16、32スレッドは測定機の CPU 数を超えるため未測定。

| スレッド数 | Cerebrum | Stockfish 19 |
|---:|---:|---:|
| 1 | 431,628 | 967,712 |
| 2 | 884,112 | 1,881,062 |
| 4 | 1,824,216 | 3,584,818 |
| 8 | 3,909,337 | 7,009,924 |

内部処理7回の中央値は合法手生成1局面64.466 ns、着手と復元の組21.861 ns、SF19静的評価1件1,682.976 ns。入力集合が異なるため探索時間の内訳には換算できない。Stockfish の内部関数との直接比較や IPC・分岐予測・キャッシュミスのハードウェア計測は未実施。

## 最短詰みの初手

KQvK で5、7、9、11、13、15 ply の詰みを各6局面。Syzygy で最短手が一意となるものを抽出し、対局エンジン側のテーブル参照を停止。白のクイーンが取られると勝てなくなるため、この勝ち局面に限り最短のゼロイングまでの距離を詰みの距離に使える。1局面100 ms で最短手を最終出力したのは A 27/36、B 26/36。最終回答が正しく、かつ以降の主変化の先頭が正解から外れなくなった時点が開始後10 ms 以内だった局面は A 19件、B 11件。わずか1問の差、限定された終盤、主変化の報告頻度に左右される。一般局面で同一精度に到達する時間の優位は未確認。

## 実装と試行

- 盤面表現、反復深化、PVS、Null move、ProbCut、LMR、特異延長、静止探索、履歴、置換表、並列探索は Cfish を基盤とする。Stockfish 19 の探索を全面移植したものではない。
- NNUE は特徴の多重集合の差を更新する。AVX-512 による累積値の分割処理と活性化を加えた比較で探索速度中央値が 410,491 から 466,946 NPS に上昇。8局面各3回、220 ms。開発中ビルドの比較で、旧版バイナリは同梱していない。
- 別の静的評価キャッシュは 418,715 対 419,542 NPS で利点を検出できず、既定無効。
- 評価変動は連続する完了深度の最善値の差の絶対値を240で打ち切り、重み1/4の指数移動平均で推定する。Volatility で探索窓、UncertaintyTime で最適時間を調整できる。Correction は手番とポーン構造ごとに静的評価と探索値との差を保存する。探索の上下界が補正方向を支持する場合に更新し、補正前の評価を置換表に入れる。
- 開発版で Correction=90、Volatility=40、UncertaintyTime=60 を設定した32局の比較は7勝5分20敗。固定3,500ノードで時間調整は作用しない。各要素の単独効果は判定できず、既定値を0のままにした。予備結果は results/exploration に分離した。
- SPSA は48局学習、16局選抜、16局検証。4係数の初期値が残った。改善を示す結果は得られず、学習済み新ネットワークの作成も行っていない。results/tune には設定、履歴、全棋譜を収録。
- 分岐と重みアクセスが多い特徴差分の作成および探索の局面選択が次の検証対象。現状は各評価で全特徴を列挙する。着手で変化する利きだけを追跡するためには、スライド駒の遮蔽、キャスリング、昇格、アンパッサンを含めた別の差分検証が必要。

## 回帰試験

- 標準 UCI オプション19項目の宣言を照合。python-chess から通常チェスと Chess960 を操作し、先読み、MultiPV、WDL を検証。
- 初期局面と Chess960 全960配置を含む2,972件の divide を python-chess と Stockfish 19 に照合。停止・先読み500回、ランダムな UCI 操作1,000件。FEN とキーの復元1,779件、異常な FEN 1,007件を別途確認。
- NNUE の生スコアと最終静的評価を native 版4,818件、汎用版1,600件で照合し不一致0。共通の局面を含む。特徴番号を合成盤面10万件で公式ソースと照合。
- Syzygy は外部 KQvK で WDL=2、DTZ=3、探索時のヒットと勝ちの維持を確認。すべての駒組合せを網羅していない。
- 並列探索終了時の競合を検出し、状態をアトミック変数に変更。再実行した TSan 4スレッド深さ6で警告なし。ASan＋UBSan で回帰試験を実行。LeakSanitizer は実行環境の制約で停止したため無効化した。全データ競合の不存在、長期無停止運転、静的解析による網羅的な安全性は未確認。
- build-tests.log は順に ASan＋UBSan、固定版、AVX2版、PGO版、Clang 19版。thread.log は TSan、verification.log は通常の検証記録。再ビルド比較ではコンパイル日の違いを避けるため Makefile で SOURCE_DATE_EPOCH の既定値を固定した。

## 再現コマンド

既存の結果を残すため出力先を local に変更した。比較相手のパスを実際の配置に合わせる。

```sh
sf=/path/to/stockfish
mkdir -p local
make native
taskset -c 1 python3 tools/compare.py ./cerebrum-native "$sf" --ms 350 --positions 8 --repeats 4 > local/compare.csv
for n in 1 2 4 8; do
    python3 tools/compare.py ./cerebrum-native "$sf" --threads "$n" --perft 0 --positions 4 --ms 350 --repeats 2 > "local/scale-$n.csv"
done
python3 tools/resources.py ./cerebrum-native "$sf" > local/resources.csv
python3 tools/accuracy.py ./cerebrum-native "$sf" > local/accuracy.csv
python3 tools/match.py --engine ./cerebrum-native --baseline "$sf" --tc 1+0.01 --games 48 --jobs 4 --seed 2431 --out local/blitz
python3 tools/match.py --engine ./cerebrum-native --baseline "$sf" --tc 10+0.1 --games 8 --jobs 2 --seed 7281 --out local/rapid
python3 tools/match.py --engine ./cerebrum-native --baseline "$sf" --nodes 6000 --games 24 --jobs 2 --seed 329 --out local/nodes
python3 tools/tune.py --engine ./cerebrum-native --games 48 --jobs 2 --batch 8 --select-every 3 --select-games 8 --holdout-games 16 --nodes 3000 --pgn --output local/tuned.toml
python3 tests/check.py ./cerebrum-native --reference "$sf" --strict-options --seed 38927 --random 2000 --all960 --stress 500 --fuzz 1000
python3 tests/nnue.py ./cerebrum-native "$sf" --random 2000 --all960 --final
python3 tests/state.py ./cerebrum --all960 --random 800 --malformed 1000
python3 tests/syzygy.py ./cerebrum /path/to/syzygy
python3 tools/audit.py
```
