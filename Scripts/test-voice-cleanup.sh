#!/usr/bin/env bash
# What voice input writes for what the recognizer wrote: replacements
# (DataTables/voice-replacements.txt), numbers and spacing, through
# `voice-cli finish`. Needs the voice models installed (it punctuates with
# one); skips when they are not.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PACKAGE_DIR="$ROOT_DIR/ChiaKey-Source/Frameworks/BearSparkVoice"
MODELS="${BEARSPARK_VOICE_MODELS:-$HOME/Library/Application Support/BearSpark/Voice/Models}"

if [ ! -d "$MODELS" ]; then
  echo "test-voice-cleanup: skipped, no models at $MODELS"
  exit 0
fi

/usr/bin/swift build --package-path "$PACKAGE_DIR" -c release --product voice-cli >/dev/null
CLI="$(/usr/bin/swift build --package-path "$PACKAGE_DIR" -c release --show-bin-path)/voice-cli"

# recognizer output <TAB> what voice input should write
CASES=$(cat <<'EOF'
我买了一台三 D猎印机	我買了一台 3D 列印機。
三d打印机	3D 打印機。
请帮我打印这份文件	請幫我打印這份文件。
把资料传到live群组	把資料傳到 LINE 群組。
传到 Live 群组	傳到 LINE 群組。
LIVE群主有人吗	LINE 群組有人嗎？
加我live	加我 LINE。
live ID是多少	LINE ID 是多少？
看live直播	看 live 直播。
赖群主	LINE 群組。
四K电视	4K 電視。
做a四美编设计	做 A4 美編設計。
b五的笔记本	B5 的筆記本。
m二晶片	M2 晶片。
h一n一	H1N1.
q三财报	Q3 財報？
我的iphone十五	我的 iPhone 15。
装了usb 三点零	裝了 USB 3.0。
ios 十七点二	iOS 17.2.
google 一下	Google 一下。
pdf 两份	PDF 2 份。
line 三个群组	LINE 3 個群組。
三 iPhone	三 iPhone。
第三D	第三 D。
我有三台电脑	我有 3 台電腦。
二点零版	2.0 版。
一起去	一起去。
EOF
)

inputs=()
expected=()
while IFS=$'\t' read -r said want; do
  inputs+=("$said")
  expected+=("$want")
done <<< "$CASES"

got=()
while IFS= read -r line; do got+=("$line"); done < <(
  "$CLI" "$MODELS" finish "${inputs[@]}" 2>/dev/null | tail -n "${#inputs[@]}")

failures=0
for i in "${!inputs[@]}"; do
  if [ "${got[$i]:-}" != "${expected[$i]}" ]; then
    echo "FAIL: ${inputs[$i]} -> ${got[$i]:-} (want ${expected[$i]})"
    failures=$((failures + 1))
  fi
done

if [ "$failures" -gt 0 ]; then
  echo "test-voice-cleanup: $failures failure(s)"
  exit 1
fi
echo "test-voice-cleanup: OK (${#inputs[@]} cases)"
