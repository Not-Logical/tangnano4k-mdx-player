# Tang Nano 4K MDX player

X68000 の MDX（MXDRV）曲データを、Sipeed Tang Nano 4K（Gowin GW1NSR-4C）で演奏するプレーヤーです。
FM 音源は FPGA 上の YM2151 互換コア（IKAOPM）、シーケンサと ADPCM/PCM（PDX）の合成はチップ内蔵の Cortex-M3 で動かしています。

*An MDX (X68000 / MXDRV) music player for the Sipeed Tang Nano 4K: YM2151 (IKAOPM) in the FPGA fabric, sequencer and PDX ADPCM/PCM mixing on the built-in Cortex-M3, songs streamed from a microSD card, I2S output to a PCM5102A DAC.*

## 特長

- FM：IKAOPM（YM2151 互換、4 MHz 相当）。62.5 kHz → 46.875 kHz のリサンプラを通して I2S（PCM5102A）へ出力
- ADPCM / PCM：PDX をチップ内蔵の 64 Mbit HyperRAM に読み込み、M3 のソフトウェアミキサで最大 8 チャンネル（MSM6258 ADPCM、PCM8 互換の 16 bit / 8 bit PCM）
- 曲データは microSD から読み、曲を開くときに HyperRAM へ写して演奏（演奏中はカードにアクセスしない。M3 の RAM は 8 KB）
- 1.3" 128×64 OLED（SH1106、I2C）、ロータリーエンコーダとスイッチで操作
- 曲のタイトル（Shift_JIS）を 16 ドットの東雲ゴシック（太字）で表示。画面に入りきらないタイトルは横スクロール
- ルートと 1 階層下のフォルダの `*.MDX` を再生。PDX は MDX と同じフォルダから読み込み

## ハードウェア

接続は [docs/hardware_connections.md](docs/hardware_connections.md) にまとめています。

- Sipeed Tang Nano 4K
- PCM5102A DAC モジュール（I2S、SCK は GND）
- SH1106 OLED モジュール（I2C、3.3 V）
- microSD ソケット（SPI モード、FAT16/FAT32）
- ロータリーエンコーダ（SW1/SW2）、押しボタン SW3〜SW5（ボード上の S1/S2 も使用）
- デバッグ用 USB-UART（ピン 47、115200 bps、送信のみ）

## 操作

| キー | 動作 |
|---|---|
| S1 | 再生中の曲を先頭から再生 |
| S2 | 次の曲（再生中のフォルダ内） |
| SW3 | 一時停止 / 再開 |
| エンコーダ | 曲・フォルダの選択 |
| SW4 | 選んだ曲を再生 / 選んだフォルダに入る |
| SW5 | ルートフォルダに戻る |

## ビルド

### FPGA

1. Gowin EDA（V1.9.12.03 で確認）を用意します。
2. EMPU（Cortex-M3）の IP は再配布できないため含めていません。[fpga/empu/README.md](fpga/empu/README.md) の手順で生成してください。
3. `fpga/` ディレクトリで `gw_sh build.tcl` を実行すると `fpga/impl/pnr/tangnano4k_mdx.fs` ができます。

### ファームウェア（Cortex-M3）

Keil MDK（MDK-Lite 5.37 / Arm Compiler 6.18 で確認）で `fw/keil/mdx_player.uvprojx` をビルドすると、`fw/keil/Objects/mdx_player.bin` ができます。
コマンドラインでは `UV4.exe -b fw/keil/mdx_player.uvprojx` です。

ビルド済みの `fpga/impl/pnr/tangnano4k_mdx.fs` と `fw/keil/Objects/mdx_player.bin` もリポジトリに入れています。

### 書き込み

Gowin Programmer の MCU モード（embedded flash に FPGA と MCU の両方を書く操作、CLI では `--run 29`）で、`.fs` と `.bin` を指定して書き込みます。
FPGA だけを試すときは SRAM Program でも動きます（M3 のファームは前回書いたものが使われます）。

## microSD

```
/                 ← ここに *.MDX を置いても可
/FONT16.FNT       ← あれば曲のタイトルを日本語で表示（sd/FONT16.FNT をコピー）
/Bosconian/       ← フォルダごとに MDX と PDX を置く
    *.MDX
    *.PDX
```

## ライセンス

GNU General Public License v3.0（[LICENSE](LICENSE)）。シーケンサ（`fw/src/mdx.c`）は GPLv3 の [mdxtools](https://github.com/vampirefrog/mdxtools) の MXDRV 実装を参考にしています。

同梱している第三者のソースは、それぞれのライセンスに従います。

- `fpga/rtl/ikaopm/`：[IKAOPM](https://github.com/ika-musume/IKAOPM)（BSD 2-Clause、`fpga/rtl/ikaopm/LICENSE`）。BSRAM 節約のための小さな変更を加えています（`LOCAL_PATCHES.txt`）
- `fw/fatfs/`：[FatFs](http://elm-chan.org/fsw/ff/)（ChaN、`fw/fatfs/LICENSE.txt`）
- `sd/FONT16.FNT`：東雲ゴシック 16 ドット太字（shnmk16b / shnm8x16rb、The Electronic Font Open Laboratory、パブリックドメイン。Debian の xfonts-shinonome で入手可）を `tools/gen_font16.js` で変換したもの
- `tools/gen_font16_ttf.js` を使うと、16 ドットのグリッドで作られた TrueType フォント（DotGothic16 など）から同じ形式の FONT16.FNT を作れます
