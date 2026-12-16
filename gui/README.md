# Kifu Chess 1.0.0

Debian 用の日本語チェス盤。初期設定は白がプレイヤー、黒が同梱の Cerebrum。チェス盤、棋譜、CPU との通信はすべて PC 内で動作する。通常チェス用。サーバーへの接続、他のアプリからの局面取得、ネット対局への自動入力は行わない。

## 起動

配布パッケージのあるディレクトリで実行する。Debian amd64 向け。アプリ一覧の「ゲーム」からも起動できる。

```sh
sudo apt install ./cerebrum-board_0.3.0_amd64.deb
kifu-chess
```

Stockfish を使う場合は次のコマンドで追加できる。バージョンは Debian の配布内容に従う。Stockfish 19 固定にする場合は公式 Linux 配布物を展開し、実行権限を付けた上で「エンジン設定」から実行ファイルを選択する。

```sh
sudo apt install stockfish
```

## 操作

- 駒をクリックすると移動先が点または輪で表示される。移動先をクリックするか、駒をドラッグする。昇格するときは駒を選ぶ。キャスリングはキングを移動先まで動かす。
- 黒で指す場合は「担当を交換」で白を CPU にして、「盤を反転」で黒を手前にする。反転だけなら対局中も担当と手番は変わらない。
- 盤の上下の欄で白・黒それぞれを「プレイヤー」「CPU · Cerebrum」「CPU · Stockfish」から選ぶ。両方を CPU にすると自動対局になる。両方をプレイヤーにすると手動で両側を操作できる。
- 「戻す」「進む」は片側の着手ごと。棋譜の着手を押すとその直後へ、手数を押すとその行の最初の着手直前へ移る。履歴移動と棋譜読込では CPU が止まる。停止中はどちらの色でも手で指せる。続きの手を変えると、それより後の履歴を消して新しい手順を採用する。
- 「CPU を再開」で現在の担当設定に戻る。手番が CPU ならその場から思考を開始する。思考時間は CPU の1手ごとに適用。思考中に設定を変更すると、その局面から探索をやり直す。評価値は白側から見た値で、正なら白優勢、負なら黒優勢。
- 「棋譜・局面の読み書き」から FEN または PGN を貼り付け、ファイルを読み込み、現在の局面や棋譜をコピー、PGN 保存ができる。クリップボードはコピーを選んだときだけ書き換える。
- 三度の同一局面と50手ルールは現在の局面で成立した時点で自動的に引き分けとする。

| キー | 動作 |
|---|---|
| F | 盤の反転 |
| ← または Ctrl+Z | 1手戻す |
| → または Ctrl+Y | 1手進む |
| Home / End | 初期局面 / 最終局面 |
| Space | CPU を停止・再開 |
| Ctrl+N | 新規対局 |
| Ctrl+O / Ctrl+S | 読込 / 棋譜保存 |
| Esc | 駒の選択解除 |

## 設定と保存範囲

「エンジン設定」で実行ファイルを選択する。実行可能なローカルの UCI プログラムを指定する。設定欄はコマンドライン引数を解釈しない。初期検出先は同梱ファイル、ソースツリーの bin、/usr/games、/usr/local/bin、/usr/bin、PATH。Stockfish が見つからないときは Stockfish の選択時にも設定画面が開く。スレッド数とハッシュ容量は各 CPU 用プロセスごとの上限。初期値は1スレッド、64 MB。設定は通常 ~/.config/kifu-chess/settings.json に保存する。両方を CPU にしたまま再起動すると一時停止から始まる。

新規対局、読込、終了で現在の棋譜が消えるので、残す場合は先に Ctrl+S で保存する。PGN 取込は先頭の対局の本譜のみ。保存対象は現在選んでいる手まで。分岐、注釈、原本のプレイヤー名や大会名は保存しない。1回の読込は100万文字、PGN は2,048半手が上限。チェス盤の向きと担当は棋譜とは独立。

## ソースから使う

Python 3.11 以上、PyQt5 と QtSvg を利用する。chess パッケージのソースは同梱済み。以下は ZIP を展開したルートで実行する。

```sh
sudo apt install build-essential curl ca-certificates python3 python3-pyqt5 python3-pyqt5.qtsvg fonts-noto-cjk
make -j4
/usr/bin/python3 gui/kifu.py
```

エンジンを自身の CPU 向けに最適化する場合はルートで make native を実行し、生成された cerebrum-native を設定画面の Cerebrum 欄に指定する。amd64 用パッケージは dpkg-deb で再生成できる。

```sh
make -j"$(nproc)"
bash scripts/debs.sh 0.3.0
/usr/bin/python3 gui/test_engine.py /usr/games/stockfish ./cerebrum
/usr/bin/python3 gui/test_gui.py ./cerebrum /usr/games/stockfish
```

テストは一時的な設定ディレクトリを使う。test_gui.py は画面なしで Qt のマウス・キー入力を実行する。配布ファイルとライセンスは NOTICE および LICENSE を参照。
