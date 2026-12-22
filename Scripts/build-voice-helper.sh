#!/bin/bash
# Builds voice input's helper, BearSparkVoice.app, from the BearSparkVoice Swift
# package and puts it in the given folder (normally
# BearSpark.app/Contents/SharedSupport). Not signed: the install and release
# scripts sign it with the rest of the bundle.
#
#   Scripts/build-voice-helper.sh <output dir> [--bundle-id <id>]
#
# The models are not part of it; they live in
# ~/Library/Application Support/BearSpark/Voice/Models (see Docs/VoiceInput.md).
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
PACKAGE_DIR="${ROOT_DIR}/ChiaKey-Source/Frameworks/BearSparkVoice"
SOURCE_DIR="${ROOT_DIR}/ChiaKey-Source"

OUT_DIR="${1:?usage: build-voice-helper.sh <output dir> [--bundle-id <id>]}"
shift
BUNDLE_ID=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --bundle-id) BUNDLE_ID="$2"; shift 2 ;;
    *) echo "unknown option $1" >&2; exit 1 ;;
  esac
done

/usr/bin/swift build --package-path "${PACKAGE_DIR}" -c release --product BearSparkVoiceHelper >&2
BIN_DIR="$(/usr/bin/swift build --package-path "${PACKAGE_DIR}" -c release --show-bin-path)"

APP="${OUT_DIR}/BearSparkVoice.app"
/bin/rm -rf "${APP}"
/bin/mkdir -p "${APP}/Contents/MacOS" "${APP}/Contents/Resources/VoiceData/OpenCC"
/bin/cp "${BIN_DIR}/BearSparkVoiceHelper" "${APP}/Contents/MacOS/BearSparkVoice"
/bin/cp "${PACKAGE_DIR}/Helper/Info.plist" "${APP}/Contents/Info.plist"
if [[ -n "${BUNDLE_ID}" ]]; then
  /usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier ${BUNDLE_ID}" "${APP}/Contents/Info.plist"
fi

DATA="${APP}/Contents/Resources/VoiceData"
for f in STPhrases STCharacters TWVariantsPhrases TWVariants; do
  /bin/cp "${SOURCE_DIR}/ModulePackages/OVOFHanConvert/OpenCC/${f}.txt" "${DATA}/OpenCC/"
done
/bin/cp "${SOURCE_DIR}/ModulePackages/OVOFHanConvert/OpenCC/LICENSE" "${DATA}/OpenCC/"
/bin/cp "${SOURCE_DIR}/DataTables/voice-casing.txt" "${SOURCE_DIR}/DataTables/voice-replacements.txt" \
  "${SOURCE_DIR}/DataTables/english-words.txt" "${DATA}/"

echo "${APP}"
