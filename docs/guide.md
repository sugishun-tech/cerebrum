# ビルドと UCI の使い方

Cerebrum は Debian 13 amd64 向けの C17 製チェスエンジン。Cfish を基に、Stockfish 19 の評価ネットワークを C で実行する。エンジン単体の動作に Python や Stockfish のインストールは不要。

## Debian パッケージを選ぶ

[GitHub Releases](https://github.com/sugishun-tech/cerebrum/releases) から用途に合うファイルを選ぶ。ファイル名の `0.8.0` は版番号の例。保存先で [README のインストール手順](../README.md) を実行する。

| 目的 | パッケージ | インストール後の使い方 |
|---|---|---|
| 日本語チェス盤で指す | `cerebrum-board_0.8.0_amd64.deb` | `kifu-chess` で起動。内蔵エンジンは `/usr/lib/kifu-chess/cerebrum` |
| 他の GUI や端末から使う | `cerebrum-engine_0.8.0_amd64.deb` | `/usr/bin/cerebrum` を UCI エンジンとして指定 |

両パッケージは共存できる。ボード版は旧 `kifu-chess` パッケージを置き換える。両方の deb と同じリリースの `SHA256SUMS` が手元にあれば、同じディレクトリに置いて `sha256sum -c SHA256SUMS` で照合できる。

初期設定では白がプレイヤー、黒が Cerebrum。「担当を交換」で白黒を交代し、「盤を反転」で表示の向きを変える。盤の上下で各色を個別に設定できる。Stockfish も選ぶ場合は `sudo apt install stockfish` で追加するか、「エンジン設定」で実行ファイルを指定する。[Kifu Chess の操作と PGN の読み書き](../gui/README.md)

## ソースからビルドする

以降は展開したソースのルートで実行する。汎用版を作り、初期局面を深さ 12 まで読む例を示す。`bestmove` が選んだ手を表す。

```sh
sudo apt install build-essential curl ca-certificates
make -j4
./cerebrum go depth 12
```

初回は [取得スクリプト](../scripts/network.sh) が `nn-1a298aa575a0.nnue` をダウンロードする。[SHA-256](../network.sha256) を照合後、重みを実行ファイルに埋め込む。既に同じファイルがある場合はルートに置き、`make check-net` で確認してからビルドできる。既存ファイルが検査に失敗した場合は別の場所へ退避してから再取得する。取得できない場合は [Stockfish 19 からの復元方法](nnue.md) を参照。

ソースからチェス盤も起動する場合は、上の手順に続けて次を実行する。

```sh
sudo apt install python3 python3-pyqt5 python3-pyqt5.qtsvg fonts-noto-cjk
/usr/bin/python3 gui/kifu.py
```

チェス盤はルートの `cerebrum` を検出する。自分の CPU 向けに最適化した版を使うには `make -j4 native` を実行し、「エンジン設定」で `cerebrum-native` を選ぶ。CPU 固有の命令を使うため、別の PC ではその PC で再ビルドする。[その他のビルドとテスト](development.md)

## 端末から UCI で操作する

`./cerebrum` を引数なしで起動する。単体パッケージ版なら `/usr/bin/cerebrum` を使う。次の入力例では 1.e4 c5 の後の白の手を約 1 秒で求める。

1. `uci` を入力し、オプション一覧の最後に `uciok` が出るまで待つ。
2. 次の行を入力する。`Threads` が探索スレッド数、`Hash` が置換表の容量（MiB）。利用できる CPU とメモリに合わせて指定する。

```text
setoption name Threads value 2
setoption name Hash value 64
setoption name UCI_ShowWDL value true
ucinewgame
isready
```

3. `readyok` を受け取ったら局面と探索条件を入力する。

```text
position startpos moves e2e4 c7c5
go movetime 1000
```

4. `bestmove` を待つ。次の局面を調べるには `position` と `go` を送り直す。`quit` は進行中の探索も止めて終了する。

| 目的 | 入力 |
|---|---|
| 時間を決めずに解析 | `go infinite` で開始し、`stop` を入力して `bestmove` を待つ |
| 候補を 3 手表示 | 探索前に `setoption name MultiPV value 3` |
| Chess960 の解析 | 局面を渡す前に `setoption name UCI_Chess960 value true`。付属のチェス盤は通常チェス専用 |
| 外部 Syzygy 終盤表 | `setoption name SyzygyPath value /path/to/tables`。表は別途用意する |

標準モードでは Stockfish 19 と同じ 19 項目を宣言する。探索手順、ハッシュキー、`eval` や `speedtest` の表示、異常入力への応答には差がある。`NumaPolicy` は Linux の探索スレッドの CPU 割り当てに使い、評価ネットワークの複製は行わない。`UCI_Elo` は強さの段階設定、WDL は勝・分・敗の推定値。どちらも Cerebrum の実戦成績による校正は行っていない。

[探索係数の変更・対局試験・配布](development.md) · [変更履歴](../CHANGELOG.md) · [出典](../NOTICE) · [ライセンス](../LICENSE)

## 短い探索と連続する局面入力

`go nodes 1` や開始直後の `stop` で指し手に点数が付く前に探索を終えた場合、合法手があれば `info depth 0 ... pv` と `bestmove` を返す。このとき評価値と勝分敗の予測は未確定なので省略する。詰み・ステイルメイトなど合法手のない局面は `bestmove (none)` になる。

GUI は通常どおり `position startpos moves ...` に全手順を渡せる。直前に検証した開始局面・規則・手順が一致すれば、続きを再生する。別の変化や長過ぎる手順にも対応し、不正な指し手を含む入力は丸ごと棄却する。

`nodestime` を使う場合、白と黒の残りノード数を別々に管理する。新しい対局では `ucinewgame` と `isready` を送り、`readyok` を待つ。取り消した先読みには加算時間を付けない。予測が当たった場合、先読み中のノードは表示に含め、残高からは `ponderhit` 以後の分を引く。`Clear Hash` は残高を維持する。

通常の持ち時間制で合法手が一つしかない場合や、初回の探索で1手詰みが確定した場合は、その時点で応手を返す。読みを続けたい場合は `go depth 12` などで明示的に指定する。
