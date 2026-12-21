#!/bin/bash
set -e

VERSION=$(grep -oP '(?<=#define VTREE_VERSION ")[^"]+' version.h)
FOLDER="vTree Gold"
ARCHIVE="vTree Gold ${VERSION}"

echo "Packaging vTree Gold v${VERSION}..."

rm -rf "$FOLDER"
mkdir -p "$FOLDER"

cp vtree config.ini.example mux_launch.sh mux_lang.ini LICENSE OFL.txt README.md "$FOLDER/"
cp -r res fonts glyph lang theme "$FOLDER/"

zip -r "${ARCHIVE}.zip" "$FOLDER"
mv "${ARCHIVE}.zip" "${ARCHIVE}.muxapp"
rm -rf "$FOLDER"

echo "Done: ${ARCHIVE}.muxapp"
