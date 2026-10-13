#!/bin/bash
set -euo pipefail

PROJECT_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
APP_PATH="$PROJECT_ROOT/dist/Dandan.app"

cd "$PROJECT_ROOT"
swift build -c release --arch arm64 --product Dandan
BIN_PATH="$(swift build -c release --arch arm64 --product Dandan --show-bin-path)"

mkdir -p "$APP_PATH/Contents/MacOS"
cp "$BIN_PATH/Dandan" "$APP_PATH/Contents/MacOS/Dandan"
cp "$PROJECT_ROOT/Packaging/Info.plist" "$APP_PATH/Contents/Info.plist"
codesign --force --sign - "$APP_PATH"

printf '已生成：%s\n' "$APP_PATH"
