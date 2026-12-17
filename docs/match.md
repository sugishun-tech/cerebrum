# UCI対局と統計の読み方

Linux と Python 3.11 以上を想定する。[ビルド](guide.md) 後にソースのルートで実行する。対局管理には同梱の `gui/chess` を使える。エンジン単体の実行に Python は不要。

```sh
export PYTHONPATH="$PWD/gui"
sf=/path/to/stockfish
python3 tools/match.py --engine ./cerebrum --baseline "$sf" \
    --games 20 --threads 1 --hash 16 --jobs 2 --nodes 5000 --out results/n5k
```

A が `--engine`、B が `--baseline`。同じ開始局面から先後を入れ替えて必ず2局ずつ指す。上の例は固定ノードでの動作確認用。探索ノードの定義と停止判定の粒度はエンジンごとに違うため、計算時間に対する棋力の評価には持ち時間を指定する。

```sh
python3 tools/match.py --engine ./cerebrum --baseline "$sf" \
    --games 200 --tc 10+0.1 --threads 1 --hash 64 --jobs 1 \
    --suite test --seed 42 --out results/clock
```

時間当たりの棋力を比べるには、A の持ち時間と加算秒だけを同じ比率で短くできる。たとえば `--tc 60+0.6 --time-ratio 0.8` なら A は48秒＋毎手0.48秒、B は60秒＋毎手0.6秒。白黒を交換しても比率は A に掛かる。丸めはミリ秒単位。この条件の得点率と区間を記録し、同時間での比較と区別する。

```sh
for ratio in 1 0.8 0.5 0.25
do
    python3 tools/match.py --engine ./cerebrum --baseline "$sf" \
        --games 100 --threads 1 --hash 64 --tc 60+0.6 --time-ratio "$ratio" \
        --out "results/ratio-$ratio"
done
```

## 対局条件

- `--threads` は各エンジンのスレッド数、`--hash` は各エンジンのハッシュ容量（MiB）、`--jobs` は同時進行する盤数。両者の Ponder は無効。時間計測時は余裕のある CPU とメモリを用意し、同じ CPU 命令セット向けに最適化したビルドを使う。CPU の割当や他プロセスの負荷はツール側では固定しない。
- `--arg-a=--config --arg-a=optimized.toml` のように引数を1個ずつ渡せる。UCI設定は `--set-a 'Move Overhead=10' --set-b 'Move Overhead=10'` の形式。エンジン側で名前や値が受理されているか事前に確認し、特に外部評価ファイルと終盤データベースの条件を記録する。
- 既定では 1 局ごとに両プロセスを新規起動し、初期化、オプション送信、`ucinewgame` と `isready` を済ませる。時計は `go` 送信直前から `bestmove` 受信までの単調時刻差を使う。通信やスケジューリングの遅れも含む。時間切れに猶予を設けず、着手が間に合った場合だけ加算秒を付与する。固定ノード時には1手300秒の監視上限を設ける。
- 時間超過、探索中の異常終了、不正着手は当事者の負け。初期化エラーは実験を停止する。現局面で同一局面の3回目の出現または50手ルールが成立した時点で自動的に引き分けとする。次の着手を予告する請求は行わない。その他の通常終局は `chess.Board.outcome()` で判定する。投了閾値は使わず、開始局面以降に `--max-plies`（既定512）半手に達すると引き分けとし、`ply cap` と区別して記録する。
- 既定の `--suite test` は独自に用意した検証用20局面。学習・選択用の `--suite train` は別の30局面。標準初期配置から空白区切りの UCI 指し手列を1行ずつ記したテキストを `--suite path/to/openings.txt` で指定できる。コメントは `#` 以降。既定では各ペアの開始局面を一様に復元抽出する。`--pairs-unique` なら重複なしで選ぶ。再現用に乱数シードを固定できるが、時間制やマルチスレッド探索には揺れが残る。
- 収録局面は動作確認用の小標本。結果の適用範囲は選んだ局面の分布、持ち時間、CPU、評価ファイル等に依存する。大規模な棋力主張には、学習や開発に使わなかった広い局面集合と独立の再実験を用意する。

## 短い試験で起動時間を節約する

`--reuse-processes` を付けると、対局を進める各ワーカーが A と B のプロセスを 1 組ずつ保持する。初期化と重みの読み込みを省ける。先後交替時も含めて毎局の開始時に両者へ `ucinewgame`、`isready` を送り、`readyok` を確認してから最初の手を読ませる。時間切れ、応答の監視上限超過、異常終了、不正着手が発生した局は通常どおり負けに数え、同じワーカーの次局では両者を再起動する。

```sh
export PYTHONPATH="$PWD/gui"
python3 tests/test_match.py
python3 tools/match.py --engine ./cerebrum-native --baseline /path/to/previous \
    --suite train --pairs-unique --games 60 --jobs 2 --nodes 4000 \
    --reuse-processes --out results/local-reuse/direct
python3 tools/check_matches.py results/local-reuse
```

再利用を指定した場合は JSON の `settings.reuse_processes` が `true` になる。プロセスを保持しても各局の開始局面、先後の決定、記録順は変えない。エンジンの実装次第では前局の探索情報が残る。各ワーカーに割り当てられる局は実行速度にも依存する。比較に使う実行ファイルについて、同じ固定ノード条件で再利用の有無を変え、PGN を照合してから使用するとよい。局をまたぐ影響を避ける場合は既定の方式を使う。

## 出力

`--out results/clock` は `results/clock.csv`、`results/clock.pgn`、`results/clock.json` を作る。既存ファイルは `--force` 指定時のみ上書きする。

- CSV は1行1局。白黒、手順、得点、終局理由、異常のあった側を記録。A と B の `moves` は実際に指した手数、`ms` はその合計時間、`nodes` は各手の最終報告ノード数の合計。最終報告に depth と nps の両方があった手を `infos` とし、`depth` と `nps` をそれぞれ積算する。時間切れの未着手分は積算しない。
- PGN は初期局面からの全手順を含む。時計は `WhiteClockMs` と `BlackClockMs` にミリ秒単位で記録する。
- JSON は完了ペアごとに更新。引数、両バイナリと開始手順集合の SHA-256、異なる開始手順の数、A から見た勝敗、統計、各側の平均時間・深度・NPS を含む。`sha256_openings` はコメントと空行を除き、各手を半角スペース 1 個、各手順を改行 1 個でつないだ文字列のハッシュ。末尾に改行を付けない。NPS は各手の自己申告値の算術平均。特に短時間の値は丸め誤差が大きい。中断時は `finished` を確認する。途中経過の区間で事後的に停止を決めると、固定標本での信頼水準は維持されない。

## 統計

白黒一組の A の合計得点を2で割った値を1標本とし、0、0.25、0.5、0.75、1の5区分の度数を `pentanomial` とする。標本平均を p として Elo 差を `400 log10(p / (1-p))` で算出する。全勝、全敗では有限の値がないため `elo` を JSON の null で表す。信頼区間の無限の端点も null とする。

`score_ci95` は独立同分布の有界なペア得点を仮定し、二項 KL ダイバージェンス D を用いた Chernoff 境界 `n D(p || q) ≤ log(2/α)` を真の平均 q について解いた保守的な区間。全ペアが同じ得点でも幅を持つ。固定標本では α=0.05。Elo 区間は両端の変換。複数の条件のうち良かったものだけを報告する選択には補正していない。

```sh
python3 tools/match.py --engine ./cerebrum --baseline "$sf" \
    --tc 10+0.1 --games 2000 --sprt 0 30 --out results/seq
```

この例では H0 を0 Elo、H1 を +30 Elo と設定する。一般化した近似 SPRT を使用し、各仮説の平均得点を制約に5区分の多項尤度を最大化する。空区分対策として全区分に0.001を加算する。対数尤度比が ±log(19) に達すれば対応する仮説で停止し、設定局数までに達しなければ `inconclusive`。並列実行時も予定順にペアを集計し、境界到達後に実行済みの余剰ペアは含めない。5%の両側の誤り確率は設計上の目安で、複合仮説や平滑化を含むため厳密な保証はない。H1 の採択だけで「少なくとも +30 Elo」とは結論できない。逐次実験の区間では n 組目に α=0.05/(n(n+1)) を割り当て、途中停止を考慮する。

## 開始局面集 v2・v3・v4

| 局面集 | 局面数 | 生成時の乱数シード | 用途 |
|---|---:|---:|---|
| [v2](../tools/openings-v2.txt) | 128 | 20261217 | 旧版と共通の開発・比較用。敗着の調査や候補の選別にも使った |
| [v3](../tools/openings-v3.txt) | 128 | 603019 | 0.6.0 の検証用。train、test、v2 と同じ開始局面を除外 |
| [v4](../tools/openings-v4.txt) | 256 | 70423 | 0.7.0 の検証用。train、test、v2、v3 と同じ開始局面を除外 |

`--suite v3` は局面集を、`--seed` はその中から選ぶ組と先後の順番を指定する。[0.6.0 の対 Stockfish 19 戦](../results/v6/fresh.json) は v3 のうち 64 組を使った。以下は同じ局面と条件で測り直す例。試験の解釈は [検証報告](results-v6.md) を参照。

```sh
export PYTHONPATH="$PWD/gui"
sf=/path/to/stockfish
make -j4 native
python3 tools/match.py --engine ./cerebrum-native --baseline "$sf" \
    --suite v3 --pairs-unique --games 128 --seed 92312 --nodes 13000 \
    --threads 1 --hash 16 --jobs 3 --out results/local-v3/fresh
python3 tools/check_matches.py results/local-v3
```

`--pairs-unique` は同じ開始局面を一度だけ選び、先後を交換して 2 局ずつ指す。v2・v3 の全 128 組を使うには `--games 256`、v4 の全 256 組を使うには `--suite v4 --games 512` と指定する。奇数の局数、局面集内の重複、組数の超過、逐次判定 `--sprt` との併用はエラーになる。比較する条件ごとに出力先を変える。重複なしで選ぶと各組が独立同分布という前提が変わる。JSON の区間は有限母集団補正を行わない参考値として扱う。

### 局面の生成と検査

[生成スクリプト](../tools/generate_openings.py) は 99 通りの定跡分岐を出発点とする。Stockfish 19 を 1 スレッド、Hash 16 MiB、MultiPV 3、4,096 ノード指定で動かし、最上位の評価から 32 cp 以内の候補を無作為に選んで手順を延ばす。最後に同エンジンの 24,576 ノード指定で白から見た評価が ±60 cp 以内の局面を採る。対局結果や Cerebrum の評価値は選別に使わない。選別に対戦相手と同じエンジンを使っており、均衡や代表性には限界がある。

- 開始局面は駒の種類ごとの枚数が両者同じで、王手中・反復・終局を除く。v2 は全局面が白番。v3 は 10、11、12、14、16 半手の手順が各 25、2、32、32、37 件あり、11 半手の 2 件は黒番。v4 はすべて白番で、12、14、16、18、20 半手の手順が各 61、68、46、46、35 件。v4 は分岐ごとに目標の手数を毎巡引き直す。
- 既存の局面集の開始局面を経由する手順と、既存の手順上にある局面で終わる手順を除く。v2 でいう既存の集は train と test、v3 ではさらに v2、v4 では v2 と v3 も含む。各集の中でも手順前後で一致する開始局面を除く。序盤の途中までは共通の手順もある。
- 局面の一致は駒配置・手番・キャスリング権・合法なアンパッサンを含む `board.epd()` で判定する。手数は比較に含めない。

次の 3 行は手元の局面集を読み、手順の合法性、駒の枚数、重複などを検査する。Stockfish による評価の再計算は行わない。

```sh
python3 tools/generate_openings.py
python3 tools/generate_openings.py --fresh
python3 tools/generate_openings.py --v4
```

`--stockfish` を付けると新たに生成する。`--path` を省略すると同梱ファイルを上書きするため、比較用には別の出力先を指定する。乱数シード、Python と chess の版、Stockfish のビルドや候補の順序が再現性に影響する。

```sh
dir=$(mktemp -d)
python3 tools/generate_openings.py --stockfish "$sf" --path "$dir/v2.txt"
cmp tools/openings-v2.txt "$dir/v2.txt"
python3 tools/generate_openings.py --fresh --stockfish "$sf" --path "$dir/v3.txt"
cmp tools/openings-v3.txt "$dir/v3.txt"
python3 tools/generate_openings.py --v4 --stockfish "$sf" --path "$dir/v4.txt"
cmp tools/openings-v4.txt "$dir/v4.txt"
```
