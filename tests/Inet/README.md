# HTTP クライアントのローカル試験

Qt 6、OpenSSL、Python 3 を使う。リポジトリ直下から次の手順で実行する。

```sh
root=$PWD
mkdir -p /tmp/guitar-inet-build
cd /tmp/guitar-inet-build
qmake6 "$root/tests/Inet/Inet.pro" CONFIG+=release
make -j4
python3 "$root/tests/Inet/transport_test.py" ./InetProbe -v
```

Python 側でループバックサーバーを起動し、各試験で子プロセスを起動する。
通信処理が戻らなければ親が独立した期限で子を強制終了して回収する。

SOCKS5 の試験では、模擬プロキシが受け取ったアドレス種別、接続先、ポートを照合する。
ドメイン名の試験には外部の名前解決を必要としない `target.invalid` を使う。
WebClient の方式選択、認証、接続応答、応答アドレスの各段階で受信を止め、
タイムアウトとキャンセルの区別と、その後の新規要求の成功を確認する。

Keep-Alive の試験では、サーバーが同じ接続上の要求に 1 から順に番号を付ける。
連続する 3 要求で `123` は接続を維持したこと、`121` は 3 回目に新しい接続を使ったことを示す。
`1-1` は 2 回目の通信に失敗し、応答本文を破棄して新しい接続で復帰したことを示す。
POST の試験ではサーバーが本文を受信した直後に切断し、受信回数が 1 回に留まることも確認する。
