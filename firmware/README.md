# Tab5 USB PCM録音ファームウェア

ホストが送ったPCMをTab5のES8388で再生し、`record` では同時にES7210の内蔵マイク入力を録音します。接続はUSB-CのUSB Serial/JTAGを使います。音源は毎回ホストから送信します。

## ビルド

ESP-IDF **v5.4.4** をESP32-P4向けにセットアップし、その環境を有効にしてからリポジトリのルートで実行します。

```sh
idf.py -C firmware build
```

出力は `firmware/build/tab5_pcm_capture.bin` です。この設定でビルドしたイメージは、ESP32-P4リビジョン v0.1〜v1.99、16 MBフラッシュ、PSRAM搭載のTab5向けです。ESP-IDF Component Managerが `firmware/dependencies.lock` に従って `esp_codec_dev` 1.5.11、`esp_io_expander` 1.2.1、`esp_io_expander_pi4ioe5v6408` 1.0.1を取得します。既定のfactory appはオフセット `0x10000` です。

既存のファームウェアを復元できる状態にしたうえで、書き込み先を確認して実行します。このコマンドはブートローダー・パーティションテーブル・アプリを書き換えます。

```sh
idf.py -C firmware -p /dev/ttyACM0 flash
```

## 録音と再生

Tab5でこのファームウェアを起動し、他のシリアルモニターを閉じます。以下のポート名はLinuxの例です。内蔵スピーカーを使う場合はヘッドホンを外します。CLIは `uv` で実行でき、単体で使う場合はPython 3.10以上とpySerial 3.5を使います。

```sh
uv run tools/capture.py record /dev/ttyACM0 take.wav --source song.wav
uv run tools/capture.py play /dev/ttyACM0 --source song.wav
uv run tools/capture.py record /dev/ttyACM0 take.wav --source song.pcm --raw
```

入力は48 kHz・16-bit・モノラルの非圧縮WAV、または `--raw` 指定時の符号付きリトルエンディアンPCMで、最大22秒です。録音WAVは48 kHz・16-bit・ステレオで、再生前0.25秒と再生後0.5秒を含み、末尾は256フレーム単位に切り上げます。

USBプロトコルでは、ホストが `LOAD <バイト数> <CRC32の8桁16進数>` をLFで送ります。Tab5が `TAB5 READY 4096`、以後 `TAB5 NEXT` を返すたび、ホストは最大4096バイトを送ります。`TAB5 ACK` の後に `REC` または `PLAY` を送ります。録音は `TAB5PCM 1 48000 2 <バイト数> <CRC32>`、バイナリPCM、`TAB5 DONE` の順に返り、CLIはCRCと終端を検証してWAVを保存します。保存先にファイルがある場合は別の名前を指定します。アップロードした音源はコマンドを一度実行すると解放されます。

## ライセンス

ファームウェアの独自コードとPC側の録音CLIは [MIT License](../LICENSE) で提供します。

ボード初期化コード [`main/board_audio.c`](main/board_audio.c) は、Espressif の [M5Stack Tab5 向けボードサポートパッケージ 1.3.1](https://components.espressif.com/components/espressif/m5stack_tab5/versions/1.3.1/readme) に由来し、[Apache-2.0](LICENSES/BSP-Apache-2.0.txt) が適用されます。著作権と変更の表示はソース内にあります。ESP-IDF、各マネージドコンポーネント、pySerial はそれぞれの配布元のライセンスに従います。
