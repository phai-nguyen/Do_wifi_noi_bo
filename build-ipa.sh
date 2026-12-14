#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
command -v xcodebuild >/dev/null || { echo 'Requires macOS + Xcode'; exit 1; }
command -v xcodegen >/dev/null || { echo 'Install XcodeGen: brew install xcodegen'; exit 1; }
xcodegen generate
xcodebuild -project WiFiLinkLab.xcodeproj -scheme WiFiLinkLab -configuration Release -sdk iphoneos -destination 'generic/platform=iOS' -derivedDataPath build CODE_SIGNING_ALLOWED=NO CODE_SIGNING_REQUIRED=NO build
mkdir -p dist/Payload
rm -rf dist/Payload/WiFiLinkLab.app
cp -R build/Build/Products/Release-iphoneos/WiFiLinkLab.app dist/Payload/
(cd dist && rm -f WiFiLinkLab-v0.1.0-unsigned.ipa && zip -qry WiFiLinkLab-v0.1.0-unsigned.ipa Payload)
echo 'dist/WiFiLinkLab-v0.1.0-unsigned.ipa (sign before installation)'
