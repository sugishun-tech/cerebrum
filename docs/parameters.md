# 調整パラメータ一覧（0.5.0）

全66項目が整数で、1刻みで指定できる。許容範囲が 0〜1 の項目は 0 で無効、1 で有効。深さの単位は ply（片側の1着手）。評価値にはエンジンの内部単位を使い、通常は 208 が 100 cp に相当する。表の初期値は同梱の `config.toml` と一致する。

動的版では `./cerebrum --config config.toml` で設定を読み込む。個別に設定する例は `./cerebrum --set TTPV=3`。拡張 UCI（`./cerebrum --extended`）では探索停止後に `setoption name Cerebrum.TTPV value 3` を送り、続けて `isready` で応答を確認する。係数の変更時には探索履歴を初期化する。固定版で表の値を変えるには再コンパイルが必要。標準の Threads 等は固定版でも変更できる。

摂動幅は [SPSA 自動調整](tuning.md) の初回に、各係数を中心値から正負に動かす量の目安。狭い区間で試すなら、まず初期値から上下に摂動幅を取って許容範囲と交わる部分を選ぶ。許容範囲内でも組み合わせによって棋力や動作の安定性は変わる。

| 項目 | グループ | 初期値 | 許容範囲 | 摂動幅 | 意味 |
|---|---|---:|---:|---:|---|
| FutilityMargin | prune | 234 | 60〜520 | 20 | 逆フューティリティ枝刈りの深さ当たりの基本余裕 |
| ProbCutMargin | prune | 209 | 90〜480 | 16 | ProbCut の基準余裕 |
| NullBase | prune | 1062 | 640〜1536 | 60 | Null move の基本削減量、256で1手 |
| LMRScale | lmr | 100 | 50〜160 | 6 | LMR の深さと手順順位に応じた項の倍率（%） |
| LMR | lmr | 1 | 0〜1 | 1 | Late Move Reductions を使う |
| LMRMinDepth | lmr | 3 | 3〜10 | 1 | LMR を開始する深さ |
| LMRHistory | lmr | 14790 | 6000〜30000 | 900 | 履歴による削減補正の除数 |
| LMRCutBonus | lmr | 3 | 0〜4 | 1 | カットノードの追加削減量 |
| LMRPVBonus | lmr | 2 | 0〜4 | 1 | 主要変化上の削減緩和量 |
| LMROffset | lmr | 503 | 0〜1023 | 48 | 削減の丸めオフセット、1024で1手 |
| LMRImproving | lmr | 915 | 250〜2500 | 70 | 評価が改善しない局面で追加削減を行う閾値 |
| NullMove | prune | 1 | 0〜1 | 1 | 検証つき Null move を使う |
| NullSlope | prune | 68 | 30〜110 | 5 | Null move の深さ係数、256で1手 |
| NullDivisor | prune | 190 | 80〜500 | 15 | β超過分から追加削減量を求める除数 |
| NullVerify | prune | 14 | 8〜22 | 1 | Null move の検証を開始する深さ |
| NullEval | prune | 70 | 0〜360 | 15 | Null move 実施に要求する静的評価の補正 |
| ProbCut | prune | 1 | 0〜1 | 1 | 捕獲手を縮小探索する ProbCut を使う |
| ProbCutImproving | prune | 44 | 0〜80 | 5 | 局面改善時の ProbCut 余裕の引き下げ幅 |
| ProbCutMoves | prune | 2 | 1〜6 | 1 | ProbCut の基本候補手数 |
| FutilityDepth | prune | 9 | 0〜13 | 1 | 逆フューティリティを適用する深さの上限、未満で適用 |
| FutilityParent | prune | 110 | 0〜440 | 16 | 親ノードのフューティリティの定数項 |
| FutilitySlope | prune | 138 | 50〜350 | 12 | 親ノードのフューティリティの深さ係数 |
| FutilityParentDepth | prune | 7 | 0〜12 | 1 | 親ノードのフューティリティの深さ上限、未満で適用 |
| LateMoveBase | prune | 3 | 1〜12 | 1 | 静かな手の探索打ち切り手数の定数項 |
| LateMovePruning | prune | 1 | 0〜1 | 1 | 静かな手を順位で枝刈りする |
| SEEThreshold | prune | 218 | 70〜500 | 15 | 捕獲手の静的交換評価の許容損失係数 |
| SEEQuiet | prune | 30 | 19〜50 | 2 | 静かな手の静的交換評価の二次係数 |
| QMargin | prune | 240 | 0〜420 | 12 | 静止探索のフューティリティの余裕 |
| Singular | search | 1 | 0〜1 | 1 | 特異延長を使う |
| SingularDepth | search | 6 | 6〜16 | 1 | 特異延長の最低深さ |
| SingularDouble | search | 140 | 65〜360 | 10 | 二重延長の評価差閾値 |
| IIRDepth | search | 6 | 5〜16 | 1 | 置換表に候補手がない場合に探索の深さを減らし始める深さ |
| Aspiration | search | 12 | 4〜180 | 3 | 初期探索窓の半幅 |
| AspirationGrowth | search | 5 | 1〜40 | 1 | 探索窓を広げる際の加算幅 |
| HistoryBias | search | 4741 | 0〜12000 | 350 | 履歴スコアから引く値 |
| HistoryLinear | search | 231 | 215〜260 | 3 | 履歴更新ボーナスの一次係数 |
| TTDepthBonus | search | 4 | 0〜12 | 1 | 既存の置換表項目を上書きしやすくする深さの余裕 |
| TTAge | search | 8 | 0〜24 | 1 | 置換表の世代当たりの深さペナルティ |
| EvalScale | eval | 100 | 50〜160 | 4 | SF19 評価値の倍率（%） |
| EvalTempo | eval | 0 | -60〜60 | 4 | SF19 の手番側に加える値 |
| TimeScale | time | 100 | 30〜200 | 5 | 標準思考時間の算出に使う残り時間の倍率（%） |
| TimeCap | time | 80 | 30〜95 | 3 | 1手の最大思考時間を残り時計に対して制限（%） |
| TimeReserve | time | 2 | 0〜30 | 1 | 停止判定で最大時間から差し引く値（通常はミリ秒） |
| TimeHorizon | time | 50 | 15〜90 | 3 | 時間配分で想定する残り手数の上限 |
| TimeStable | time | 9 | 2〜20 | 1 | 最善手が変わらないとき、時間配分を段階的に減らすための基準深さ差 |
| TimeInstability | time | 200 | 0〜500 | 15 | 最善手の変化回数に対する時間配分の感度（%） |
| TimeDepth | time | 58 | 20〜95 | 3 | 反復の進行を抑える時間比率（%） |
| TimePoll | time | 256 | 16〜2048 | 32 | 探索関数を何回呼ぶごとに時計を確認するかの上限 |
| Volatility | experimental | 20 | 0〜100 | 8 | 評価変動に応じて探索窓を広げる倍率（%） |
| UncertaintyTime | experimental | 0 | 0〜100 | 8 | 評価変動に応じて思考時間を加算する倍率（%） |
| Correction | experimental | 110 | 0〜180 | 12 | 手番、ポーン構造、白黒別の駒配置に基づく評価残差補正の倍率（%） |
| CorrectionRate | experimental | 6 | 1〜32 | 2 | 評価残差の更新率。深さと評価差に掛けて更新量を決める |
| NullReeval | search | 1 | 0〜1 | 1 | Null move 後に静的評価を再計算する |
| EvalCache | experimental | 0 | 0〜1 | 1 | スレッド別に16,384件の静的評価をキャッシュする |
| TTPV | search | 2 | 0〜6 | 1 | 置換表の上書き可否を判定するとき、保存する主要変化（PV）の深さに加算する手数 |
| TTFresh | search | 1 | 0〜1 | 1 | 置換表で古い世代の項目を見つけた場合、深さにかかわらず新しい探索結果で上書きする |
| TimePanic | time | 1000 | 0〜2500 | 100 | 残り時間がこの値（ミリ秒）未満なら、配分で想定する残り手数を短縮する。0 で短縮を無効にする |
| TimeIncrement | time | 85 | 0〜100 | 5 | 各手の加算時間から通信などの遅延に備えて差し引く割合の上限（%） |
| SearchSelective | search | 1 | 0〜1 | 1 | 浅い節の静止探索への切り替え、逆フューティリティ、Null move、ProbCut、内部反復の短縮判定に新版の規則を使う |
| RazorQuadratic | prune | 285 | 120〜700 | 24 | 評価値が α を下回る幅から静止探索へ切り替える閾値を求める係数。深さの二乗を掛ける |
| RFPPercent | prune | 24 | 10〜100 | 3 | 新版の逆フューティリティの基準値を求めるため FutilityMargin に掛ける割合（%） |
| FailHighWeight | prune | 42 | 0〜100 | 5 | 早期に探索を打ち切る際、評価値の β 超過分を戻り値に残す割合（%） |
| QSelective | search | 1 | 0〜1 | 1 | 駒取り・成りを中心に静止探索を行う。9 駒以下で手番側にルークかクイーンがあるとき、入り口で駒を取らない王手も候補にする。直前の手への取り返しを一部の枝刈りから外す |
| QSeeMargin | prune | 48 | 0〜140 | 6 | 新版の静止探索で、静的交換評価（SEE）による最終判定で許す損失の大きさ |
| DynamicLMR | lmr | 1 | 0〜1 | 1 | 王手、置換表の候補手、着手履歴で LMR の短縮幅を補正し、探索結果に応じて再探索の深さも変える |
| LMRResearch | lmr | 52 | 20〜200 | 8 | 短縮探索でそれまでの最良値を上回ったとき、再探索をさらに1手深くするための評価差の閾値 |

## 依存関係と計算例

### 置換表

`TTAge` は置換候補を選ぶ際に、経過世代数に応じて保存済みの深さを割り引く。候補決定後、同じキーの結果を書き込む深さの条件は「新しい深さ＋PV の場合の TTPV ＞ 以前の深さ−TTDepthBonus」。TTPV は判定だけに使い、保存する深さには加えない。既定値なら、同一世代で深さ12の項目に対して深さ7の PV は 7＋2 ＞ 12−4 なので上書きできる。確定値を保存する場合や、TTFresh が有効で世代が異なる場合も上書きできる。TTFresh を無効にしても他の上書き条件は残る。

### 時間配分

- `TimePanic` は GUI が `movestogo` を指定していない対局で使う。しきい値未満では `TimeHorizon × 残りミリ秒 ÷ TimePanic` の整数部分を取り、最低1手とする。既定値なら残り500ミリ秒で50手から25手に短縮する。
- `TimeIncrement` は加算時間があるときに使う。将来の1手ごとの遅延見積もりには `Move Overhead` と「加算時間 × TimeIncrement ÷ 100」の小さい方を採用する。既定値で加算が10ミリ秒、Move Overhead が10ミリ秒なら、整数計算で8ミリ秒を確保する。現在の手の遅延見積もりは別途差し引く。
- Time 系の配分と UncertaintyTime は時計付き対局に関係する。自動調整では `--tc` を使う。TimePoll は固定時間・ノード上限の停止判定にも作用する。Volatility と UncertaintyTime は評価変動の推定だけを共有し、探索窓と時間配分に別々に反映する。

### 探索

0.5.0 の評価補正は手番ごとにポーン構造、白の非ポーン配置、黒の非ポーン配置を別々に記録し、2 対 1 対 1 の重みで合成する。履歴値は内部評価単位の 16 倍。対象となる探索結果と静的評価の差に深さと `CorrectionRate` を掛け、16 で割って ±768 に制限したものを更新量 b とする。各履歴値 h に対して `h += b - h * abs(b) / 4096` を適用する。探索時には重み付き和に `Correction` を掛けて 6400 で割った値を静的評価に加える。補正前の静的評価を置換表に保存し、スレッド固有の補正を再利用時に重ねない。

- `SearchSelective` を有効にすると、RazorQuadratic と RFPPercent を使う。静止探索への早期切り替えは、王手を受けていない主要変化外の節などで深さ3以下に限定する。RFPPercent は深さや置換表の命中状況による補正前の値に作用する。IIRDepth 以上で候補手がないとき、新版では主要変化またはカットを見込む節で1手短縮する。旧版では主要変化で2手短縮する。
- `FailHighWeight` は SearchSelective による逆フューティリティの打ち切りと、QSelective による静止探索で指さずに評価を返す打ち切りで共有する。β が100、評価値が150、係数が42なら、対象条件で返す値は 100＋50×42÷100＝121。
- `QSeeMargin` は QSelective のときに使用する。取り返しでも最終的な SEE 判定は残る。王手を受けた局面では回避手を生成する。
- `DynamicLMR` には LMR を有効にする必要がある。短縮探索が α を超え、現在の最良値との差が LMRResearch より大きい場合に、深さ制限などの条件下で再探索を1手深くする。LMR を無効にしても、枝刈りの見積もり深さには LMRScale、LMROffset、LMRImproving を使う。
- Null 系の削減係数は NullMove、ProbCut 系は ProbCut、Singular 系は Singular、LateMoveBase は LateMovePruning が有効なときに作用する。NullReeval は残差補正中は常に有効。
- EvalScale、EvalTempo、EvalCache は SF19 用。CorrectionRate は Correction が正のときだけ有効。EvalCache は設定変更・探索履歴消去の際に世代で無効化する。

[探索変更の比較結果](search-v2.md) に各機能の対局試験を収録した。GUI 用の19項目は `./cerebrum uci`、追加の定跡・従来評価の設定は `./cerebrum --extended uci` で型と範囲を確認できる。これらは TOML の対象外。ニューラルネットワークの各重み、ルール、配列長、探索内の全係数までは公開していない。
