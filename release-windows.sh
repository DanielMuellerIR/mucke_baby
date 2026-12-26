#!/bin/bash
# Erstellt auf dem Mac das geprüfte Windows-Release. Optional nur Upload in einen Entwurf.
set -euo pipefail
cd "$(dirname "$0")"
if [[ $# -ne 3 && ( $# -ne 1 || ${1:-} != --upload-draft ) ]]; then
    echo "Aufruf: $0 Setup.exe SHA256 Versionshinweise.txt oder $0 --upload-draft" >&2
    exit 2
fi
version=$(sed -nE 's/^ *static let version = "([0-9]+\.[0-9]+\.[0-9]+)"$/\1/p' Sources/Models.swift)
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || exit 1
tag="v$version"
repo=DanielMuellerIR/mucke_baby
name="MuckeBaby-$version-windows-x64.exe"
out="build/windows-release/$tag"
if [[ $# == 1 ]]; then
    python3 windows/update/pages.py verify-windows --path "$out" --tag "$tag" --repository "$repo"
    status=$(git status --porcelain)
    head=$(git rev-parse HEAD)
    [[ -z "$status" && "$(git rev-parse --verify "refs/tags/$tag^{commit}")" == "$head" ]] ||
        { echo "Sauberer, getaggter Release-Stand erforderlich." >&2; exit 1; }
    [[ "$(gh api "repos/$repo/commits/refs/tags/$tag" --jq .sha)" == "$head" ]]
    [[ "$(gh release view "$tag" -R "$repo" --json isDraft --jq .isDraft)" == true ]] ||
        { echo "Kein offener Release-Entwurf." >&2; exit 1; }
    gh release upload "$tag" -R "$repo" "$out/$name" "$out/windows-x64.json" "$out/windows-x64.json.sig"
    exit 0
fi
[[ "$(basename "$1")" == "$name" && -f "$1" && -f "$3" && ! -e "$out" ]] ||
    { echo "Setup, Versionshinweise oder freies Ausgabeverzeichnis fehlen." >&2; exit 1; }
mkdir -p build/windows-release
stage=$(mktemp -d build/windows-release/.stage.XXXXXX)
trap 'rm -rf "$stage"' EXIT
cp "$1" "$stage/$name"
digest=$(shasum -a 256 "$stage/$name" | cut -d' ' -f1)
[[ "$digest" == "$(printf '%s' "$2" | tr A-F a-f)" ]] ||
    { echo "SHA-256 stimmt nicht mit dem Windows-Build überein." >&2; exit 1; }
python3 windows/update/make-feed.py --installer "$stage/$name" --notes "$3" \
    --url "https://github.com/$repo/releases/download/$tag/$name" \
    --sparkle .vendor/Sparkle-2.9.4/bin/sign_update --output "$stage/feed"
mv "$stage/$name" "$stage/feed/"
mv "$stage/feed" "$out"
echo "Lokales Paket: $out"
