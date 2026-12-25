#!/bin/bash
# Downloads the newest fpvNOW release, checks that it arrived whole, and starts its installer. (Needs the releases to be public.)
set -eu
URL=${FPVNOW_URL:-https://github.com/snokvist/fpvNOW/releases/latest/download}
D=$(mktemp -d); trap 'rm -rf "$D"' EXIT; cd "$D"
echo "Downloading fpvNOW ..."
curl -fL --progress-bar -O "$URL/fpvnow-linux-x86_64.tar.gz" && curl -fsSL -O "$URL/sha256sums.txt"
grep ' fpvnow-linux-x86_64.tar.gz$' sha256sums.txt | sha256sum -c --quiet || { echo "The download is damaged: try again." >&2; exit 1; }
tar xzf fpvnow-linux-x86_64.tar.gz
cd fpvnow-*/ && ./install.sh "${1:---gui}"
