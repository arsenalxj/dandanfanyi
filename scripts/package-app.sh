#!/bin/bash
set -euo pipefail

PROJECT_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
APP_PATH="$PROJECT_ROOT/dist/蛋蛋翻译.app"
SIGNING_IDENTITY="Frog Local Code Signing"

cd "$PROJECT_ROOT"
if [[ ! -f Sources/Dandan/Resources/ECDICT.sqlite || ! -f Sources/Dandan/Resources/ECDICT-LICENSE.txt || ! -f Sources/Dandan/Resources/ECDICT-SOURCE.json ]]; then
    printf '缺少 ECDICT 词库资源，请先运行 python3 scripts/build-dictionary.py\n' >&2
    exit 1
fi
swift build -c release --arch arm64 --product Dandan
BIN_PATH="$(swift build -c release --arch arm64 --product Dandan --show-bin-path)"

mkdir -p "$APP_PATH/Contents/MacOS" "$APP_PATH/Contents/Resources"
cp "$BIN_PATH/Dandan" "$APP_PATH/Contents/MacOS/Dandan"
cp "$PROJECT_ROOT/Packaging/Info.plist" "$APP_PATH/Contents/Info.plist"
cp "$PROJECT_ROOT/Packaging/AppIcon.icns" "$APP_PATH/Contents/Resources/AppIcon.icns"
cp -R "$BIN_PATH/Dandan_Dandan.bundle" "$APP_PATH/Contents/Resources/"
codesign --force --sign "$SIGNING_IDENTITY" "$APP_PATH"
codesign --verify --deep --strict "$APP_PATH"

printf '已生成：%s\n' "$APP_PATH"
