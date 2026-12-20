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
