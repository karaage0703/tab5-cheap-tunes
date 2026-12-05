# Tab5 Cheap Tunes

シンプルなチップチューンを作り、M5Stack Tab5の内蔵スピーカーとマイクを通した音をWAVに録るツールです。PCでJSONの譜面を編集して音声を生成し、Tab5にはUSBで音声を渡します。

## チップチューンを作る

以下のコマンドには `uv` と Python 3.10以降を使います。生成スクリプトは Python の標準ライブラリだけで動きます。

```sh
uv run python tools/render.py examples/station-id.json station-id.wav
```

出力は48 kHz・16 bit・モノラルPCM WAVです。既存の同名ファイルを残すため、再生成時は新しい名前を指定します。

譜面の `bpm` はテンポ、`beats` は全体の拍数です。各音の `at` と `length` も拍単位です。同じチャンネル内では音を重ねず、別のチャンネルの音を重ねて和音を作ります。最大22秒まで書き出せます。

- `pulse1` と `pulse2` はパルス波です。`note` にMIDIノート番号、`duty` に0〜3を指定します。デューティ比は順に12.5%、25%、50%、75%です。
- `triangle` は32段の三角波です。`note` にMIDIノート番号を指定します。
- `noise` は15ビットのシフトレジスタを使います。`period` に0〜15を指定し、`short: true` で金属的な短周期パターンを選べます。
- パルス波とノイズの `volume` は0〜15です。`decay` に60 Hzで何ステップごとに音量を1段下げるかを指定できます。0は一定音量です。

## Tab5で再生して録音する

ESP-IDFで専用ファームウェアをビルドし、Tab5に書き込みます。既存ファームウェアを使っているTab5で試す場合は、書き込む前に復元できるバックアップを用意してください。ビルドと書き込みの手順は [ファームウェアのREADME](firmware/README.md) にあります。

Tab5のUSB Serial/JTAGポートを指定します。Linuxで `/dev/ttyACM0` に見えている場合の例です。

```sh
uv run tools/capture.py record /dev/ttyACM0 tab5-take.wav --source station-id.wav
```

再生された音を内蔵マイク2チャンネルで録音し、48 kHz・16 bitのステレオWAVに保存します。録音には再生の前後に短い余白が含まれます。元のWAVと聴き比べると、スピーカーとマイクを通したときの音色が分かります。シリアルモニターでポートを開いている場合は、録音コマンドの前に閉じます。

## 参照資料

- [NESdev Wikiの音源資料](https://www.nesdev.org/wiki/NES_APU)にある波形、タイマー、ミキサーの仕様をもとにした近似合成です。
- [M5Stack Tab5](https://docs.m5stack.com/en/core/Tab5)のES8388とES7210を使います。

## ライセンス

チップチューン生成、USB録音CLI、ファームウェアの独自コードは [MIT License](LICENSE) で提供します。ボード初期化コードの Apache-2.0 と依存ライブラリについては、[ファームウェアのライセンス節](firmware/README.md#ライセンス)を参照してください。
