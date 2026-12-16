# Stockfish 19 の評価関数

既定の重みは Stockfish 19 の公式配布版から取り出した `nn-1a298aa575a0.nnue`。Cerebrum はこのファイルをビルド時に埋め込む。対局時に Stockfish を起動する処理も、重みを外部から取得する処理もない。

```sh
make check-net
make
printf 'position startpos\neval\nquit\n' | ./cerebrum
```

Stockfish 19 の対応する実行ファイルを用意した環境では、次のように重みを再取得し、同一性を確認できる。ファイルを上書きしないよう別名を指定する。

```sh
stockfish export_net /tmp/sf19-recovered.nnue
sha256sum /tmp/sf19-recovered.nnue
cmp /tmp/sf19-recovered.nnue nn-1a298aa575a0.nnue
```

SHA-256 は `1a298aa575a085434d29027978dc36867fe9c5bcea9376654b7a8eba1e52dfc2`。配布元の記録は [公式ネットワーク集](https://github.com/official-stockfish/networks/blob/master/nn-1a298aa575a0.nnue) にある。

## C 実装と数値仕様

[Stockfish sf_19](https://github.com/official-stockfish/Stockfish/tree/sf_19/src) の `nnue/`、`evaluate.cpp`、`uci.cpp` に基づく。ライセンスと原著者はルートの LICENSE と AUTHORS に記載。

- `src/sf_features.c` が HalfKAv2_hm、FullThreats、PP_3Wide の有効な特徴番号を白黒両方から列挙する。
- `src/sfnet.c` がリトルエンディアンの重みを読み、ファイル形式、アーキテクチャ識別子、圧縮ブロックの長さ、符号付き LEB128 の範囲、各層の整合性、終端を検査する。形式識別子は改ざん検出用のハッシュではない。重みの同一性は別途 SHA-256 で確認する。
- 各視点に対して 1,024 個の 16 ビット累積値と、駒数で選択する 8 個の PSQT 累積値を持つ。両端を 0 と 255 に制限した前半と後半の積を 512 で割り、各視点 512 バイトの入力を得る。手番側を先に並べる。
- 残存駒数を N とすると、出力ヘッド番号は `(N-1)/4` の整数商。32 出力の層を 2 段使い、各段の二乗・線形活性化と最初の層のスキップ接続を合成する。整数の切り捨て順序に注意し、PSQT 項とネットワーク項をそれぞれ評価単位に直してから加算する。
- `sfnet_raw` は手番側からの内部整数値。既定設定での `sfnet_cp` は楽観度を 0 に固定し、局面の複雑性、駒の総価値、50 手ルールのカウンターで調整した静的評価をセントポーン単位に丸める。UCI の `eval` の最終行は白から見たスコアに変換する。探索用の `sfnet_eval` は Cfish の `PawnValueEg` 単位に直接丸める。探索時の評価補正や枝刈りは別に機能するため、同じ重みでも探索結果には差が出る。

## 差分更新と並列性

探索スレッドごとに、両キングの位置から選んだ64枠へ累積値と基準盤面を保存する。0.4.0 は直近の探索局面用にも 16 枠を持つ。親に相当する候補とキング位置に対応する候補から、変化したマスの少ないものを選ぶ。履歴の添字は候補を探すための手掛かりに限り、盤面の照合を省略しない。基準と現局面の差から変化した特徴行を求め、消えた行を減算し、増えた行を加算する。基礎となる方式は [0.2.0 の差分更新の仕様と測定](nnue-v2.md) を参照。この方式は親局面の履歴を必要としない。指し手を戻した局面、別の FEN、同一局面への別手順でも同じ不変条件を使える。ネットワークを交換したときは世代番号でキャッシュを無効化する。探索中の重みは読み取り専用で、交換は停止中に限る。

全結合層 2 段は入力 4 バイトを単位に重みを並べ替え、初期化時に AVX-512 VNNI、AVX2、汎用 C の順で利用可能な実装を選ぶ。AVX2 では各入力を 127 以下に制限しているため `maddubs` の 2 項の積和が符号付き 16 ビットの範囲に収まる。AVX-512 ではゼロでない入力組をマスクから抽出する。汎用 C 経路のみの検証には専用のビルドディレクトリを使う。

```sh
make MODE=scalar OUT=cerebrum-scalar CFLAGS=-DSFNET_SCALAR
python3 tests/nnue.py ./cerebrum-scalar /path/to/stockfish --all960 --final
python3 tests/nnue.py ./cerebrum /path/to/stockfish --all960 --final
```

この試験は既定設定で、駒数の 8 区間、通常チェス、Chess960、局面を直接指定する場合と手順を入力する場合を含む。王手中は Stockfish が静的評価を表示しないため対象外。新しい重みの学習や他世代の任意の NNUE アーキテクチャへの対応は含めていない。

AVX-512F と BW の両方を備えた CPU では、差分行の加減算も 512 要素単位に分け、16 個の 512 ビットレジスタに蓄積してから書き戻す。特徴の積も符号なし16ビットに収まる 255 × 255 以下に制限してから9ビット右シフトする。
