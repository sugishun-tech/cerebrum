# UCI対局と統計の読み方

Linux と Python 3.10 以上を想定し、対局管理側で Python パッケージ `chess` を使う。エンジンの実行には Python は不要。

```sh
python3 -m venv .venv
. .venv/bin/activate
python3 -m pip install chess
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
- 一局ごとに両プロセスを新規起動し、初期化、オプション送信、`ucinewgame` と `isready` を済ませる。時計は `go` 送信直前から `bestmove` 受信までの単調時刻差を使う。通信やスケジューリングの遅れも含む。時間切れに猶予を設けず、着手が間に合った場合だけ加算秒を付与する。固定ノード時には1手300秒の監視上限を設ける。
- 時間超過、探索中の異常終了、不正着手は当事者の負け。初期化エラーは実験を停止する。現局面で同一局面の3回目の出現または50手ルールが成立した時点で自動的に引き分けとする。次の着手を予告する請求は行わない。その他の通常終局は `chess.Board.outcome()` で判定する。投了閾値は使わず、開始局面以降に `--max-plies`（既定512）半手に達すると引き分けとし、`ply cap` と区別して記録する。
- 既定の `--suite test` は独自に用意した検証用20局面。学習・選択用の `--suite train` は別の30局面。標準初期配置から空白区切りの UCI 指し手列を1行ずつ記したテキストを `--suite path/to/openings.txt` で指定できる。コメントは `#` 以降。対局スクリプトは各ペアの開始局面を一様に復元抽出する。再現用に乱数シードを固定できるが、時間制やマルチスレッド探索には揺れが残る。
- 収録局面は動作確認用の小標本。結果の適用範囲は選んだ局面の分布、持ち時間、CPU、評価ファイル等に依存する。大規模な棋力主張には、学習や開発に使わなかった広い局面集合と独立の再実験を用意する。

## 出力

`--out results/clock` は `results/clock.csv`、`results/clock.pgn`、`results/clock.json` を作る。既存ファイルは `--force` 指定時のみ上書きする。

- CSV は1行1局。白黒、手順、得点、終局理由、異常のあった側を記録。A と B の `moves` は実際に指した手数、`ms` はその合計時間、`nodes` は各手の最終報告ノード数の合計。最終報告に depth と nps の両方があった手を `infos` とし、`depth` と `nps` をそれぞれ積算する。時間切れの未着手分は積算しない。
- PGN は初期局面からの全手順を含む。時計は `WhiteClockMs` と `BlackClockMs` にミリ秒単位で記録する。
- JSON は完了ペアごとに更新。引数、両バイナリと開始手順集合の SHA-256、異なる開始手順の数、A から見た勝敗、統計、各側の平均時間・深度・NPS を含む。NPS は各手の自己申告値の算術平均。特に短時間の値は丸め誤差が大きい。中断時は `finished` を確認する。途中経過の区間で事後的に停止を決めると、固定標本での信頼水準は維持されない。

## 統計

白黒一組の A の合計得点を2で割った値を1標本とし、0、0.25、0.5、0.75、1の5区分の度数を `pentanomial` とする。標本平均を p として Elo 差を `400 log10(p / (1-p))` で算出する。全勝、全敗では有限の値がないため `elo` を JSON の null で表す。信頼区間の無限の端点も null とする。

`score_ci95` は独立同分布の有界なペア得点を仮定し、二項 KL ダイバージェンス D を用いた Chernoff 境界 `n D(p || q) ≤ log(2/α)` を真の平均 q について解いた保守的な区間。全ペアが同じ得点でも幅を持つ。固定標本では α=0.05。Elo 区間は両端の変換。複数の条件のうち良かったものだけを報告する選択には補正していない。

```sh
python3 tools/match.py --engine ./cerebrum --baseline "$sf" \
    --tc 10+0.1 --games 2000 --sprt 0 30 --out results/seq
```

この例では H0 を0 Elo、H1 を +30 Elo と設定する。一般化した近似 SPRT を使用し、各仮説の平均得点を制約に5区分の多項尤度を最大化する。空区分対策として全区分に0.001を加算する。対数尤度比が ±log(19) に達すれば対応する仮説で停止し、設定局数までに達しなければ `inconclusive`。並列実行時も予定順にペアを集計し、境界到達後に実行済みの余剰ペアは含めない。5%の両側の誤り確率は設計上の目安で、複合仮説や平滑化を含むため厳密な保証はない。H1 の採択だけで「少なくとも +30 Elo」とは結論できない。逐次実験の区間では n 組目に α=0.05/(n(n+1)) を割り当て、途中停止を考慮する。

## v2 の検証用128局面

```sh
python3 tools/generate_openings.py
python3 tools/match.py --engine ./cerebrum --baseline "$sf" \
    --suite v2 --pairs-unique --games 256 --seed 42 --tc 1+0.01 \
    --threads 1 --hash 16 --jobs 1 --out results/v2-clock
```

`--pairs-unique` は同一局面を一度だけ選び、白黒を交換して2局ずつ対局する。256局なら全128組、例えば40局なら無作為に選んだ20組。局数は偶数で指定する。局面の重複、組数の超過、逐次判定 `--sprt` の併用はエラーになる。固定したシードと局数で同じ局面順を再利用できる。比較する条件ごとに出力先を変える。省略時は従来通り復元抽出。非復元抽出では各組が独立同分布という前提が変わる。JSON の区間には有限母集団補正を施していない。結果はこの局面集合と対局条件の範囲で解釈する。

`tools/openings-v2.txt` は調整に使わず、評価条件を確定してから使う。99 種類の定跡の分岐を起点に、Stockfish 19 の MultiPV 3、4,096 ノードの候補から手順を延ばした。10〜16 半手後の開始局面は白番。駒の種類ごとの枚数が両者同じで、王手中・反復・終局を除外した。手順前後で同一になる開始局面や、既存の train・test の手順に現れる開始局面も除外した。既存の開始局面を経由する手順は含めていない。定跡の序盤部分には共通の手順がある。

Stockfish 19 の1スレッド、Hash 16 MiB、24,576 ノードで、白から見た評価値が ±60 cp 以内の局面を採用した。同条件で再確認した範囲は −51〜+60 cp。これは極端な形勢差を減らすための選別で、全局面の客観的な均衡を保証しない。選別には対局結果や Cerebrum の出力を使っていない。生成は次のコマンドで別ファイルに再現できる。生成環境では Python 3.12 と chess 2.0.0 を使用した。

```sh
python3 tools/generate_openings.py --stockfish "$sf" --path /tmp/openings-check.txt
cmp tools/openings-v2.txt /tmp/openings-check.txt
```
