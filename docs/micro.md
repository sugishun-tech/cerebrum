# 内部処理の実行時間

`tools/micro.c` はエンジン本体と同じオブジェクトファイルをリンクし、単一スレッドで関数を直接呼ぶ。以下は Debian x86-64、GCC、既定のビルド設定での再現手順。

```sh
make native
gcc -O3 -std=c17 -D_GNU_SOURCE -DNDEBUG -DIS_64BIT -DNNUE \
    -DNNUE_EMBEDDED -DUSE_SSE2 -march=native -flto -pthread -Isrc \
    tools/micro.c $(find build/native -maxdepth 1 -name '*.o' ! -name main.o) \
    -lm -o micro
./micro 9 > results/micro-local.csv
```

引数は各項目の測定回数。省略時は 5 回で 1〜1000 回を指定できる。標準出力は CSV。事前に各項目の対象を一巡させてから、単調増加時計 `CLOCK_MONOTONIC` で経過時間を測る。初期化、重みの読み込み、局面の構築、UCI 通信、結果の出力は計測範囲外。ループと検算用の加算は含む。

開始局面、キャスリング、アンパッサン、昇格、王手回避などを含む 12 局面を固定した。合法手数の合計 326、着手後に王手にならない局面数 311 を python-chess と照合した。

| CSV の kernel 列 | 1 操作の内容 | 1 回あたりの操作数 |
|---|---|---:|
| generate_legal | 1 局面の全合法手を生成 | 360,000 |
| make_undo_pair | 1 手進めて元に戻す。合法手と王手判定は事前に計算 | 978,000 |
| sfnet_eval | 事前に作った子局面を 1 回評価。特徴抽出、差分更新、推論、評価値の補正を含む | 18,660 |

`ns_per_operation` は 1 操作あたりの平均ナノ秒、`operations_per_second` は 1 秒あたりの操作数を表す。各行で計測値とチェックサムを記録し、同一入力を繰り返した結果の和が最初の一巡の整数倍になるかを検査する。位置の列挙順は固定で、同じ親局面を持つ子局面が連続し、差分キャッシュが利用される。実戦探索時とはキャッシュの状態や分岐予測が異なる。比較には同じマシン、コンパイラ、ビルド設定、測定順序を使い、複数回の中央値とばらつきを確認する。各処理の単独計測から対局の勝率や Stockfish に対する速度比を推定することはできない。
