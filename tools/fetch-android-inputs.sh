#!/usr/bin/env bash
# Downloads the Android inputs AnyAndroid is tested against, OUTSIDE the
# repository (ADR-002, ADR-004: nothing extracted from an Android image and no
# Google binary is ever committed):
#   - the official Android 17 GSI x86_64 (AOSP) from developer.android.com:
#     system.img and the boot class path extracted by `anyandroid image`;
#   - optionally the GSI x86_64 with GMS, from which the GApps (GmsCore, GSF,
#     Play Store) and their permission files are extracted;
#   - optionally microG from its official F-Droid repository (microg.org);
#   - optionally R8/D8 from Google's Maven repository, to build AnyAndroid's
#     host code in Java (ADR-006; -DAA_R8_JAR=<dir>/tools/r8-<version>.jar);
#   - optionally the WebView2 loader (WebView2Loader.dll x64) from the NuGet
#     package Microsoft.Web.WebView2, for the WebView (ADR-010;
#     -DAA_WEBVIEW2_LOADER=<dir>/tools/webview2/WebView2Loader.dll);
#   - optionally MuPDF viewer (--mupdf), or it and two more applications whose native code
#     exists only for ARM (--arm64-apps: Vanilla, Square Chess, CrossWords, GoDroid), from F-Droid's official
#     repository (ADR-013; -DAA_ARM64=ON -DAA_MUPDF_APK=<dir>/apps/mupdf-270.apk
#     -DAA_CUTECALC_APK=<dir>/apps/com.sosauce.cutecalc_50009.apk
#     -DAA_SQUARECHESS_APK=<dir>/apps/com.dataespresso.squarechess_21.apk
#     -DAA_CROSSWORDS_APK=<dir>/apps/org.eehouse.android.xw4_204.apk
#     -DAA_GODROID_APK=<dir>/apps/com.samthegliderpilot.godroid_23.apk).
#
# Running it means accepting the "GSI License Agreement" shown on
# https://developer.android.com/topic/generic-system-image/releases.
#
#   tools/fetch-android-inputs.sh <output dir> [--gms] [--microg] [--r8] [--webview2] [--mupdf] [--arm64-apps]
#
# Needs curl, unzip, sha256sum, python3 and the AnyAndroid CLI: set AA_CLI to
# its path (default build/apps/cli/anyandroid.exe; on Linux, AA_CLI="wine
# /path/anyandroid.exe" — paths are then passed as Z:/...).
set -euo pipefail

GSI_BASE=https://dl.google.com/developers/android/cinnamonbun/images/gsi
# Android 17 QPR3 (CP3A.260905.010), with the SHA-256 published by Google.
AOSP_ZIP=aosp_x86_64-exp-CP3A.260905.010-16176746-81e37ae9.zip
AOSP_SHA=81e37ae9e9280497c92fbda758b998a7dfab91ab9de000021622afa868a43b70
GMS_ZIP=gsi_gms_x86_64-exp-CP3A.260905.010-16176746-3eb28f1b.zip
GMS_SHA=3eb28f1b234d0b7cea80d9cb890cc96eb84d530e2b91ceefb9009461269ae58a
MICROG_REPO=https://microg.org/fdroid/repo
# WebView2 SDK (nuget.org; its SHA-512 is checked against nuget.org's catalog too).
WEBVIEW2_VERSION=1.0.4370.26
WEBVIEW2_URL=https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/$WEBVIEW2_VERSION/microsoft.web.webview2.$WEBVIEW2_VERSION.nupkg
WEBVIEW2_SHA=1c0dacac84b70109b3fd42f90c53a0ba942abc3a87590d7a4e0ccd86e4a06cf4
WEBVIEW2_LOADER_SHA=37996d81f0f3a13e93549f74f722fce25d70b00e93e4a470c34b75d7231bfd1d
R8_VERSION=9.5.23
R8_URL=https://dl.google.com/dl/android/maven2/com/android/tools/r8/$R8_VERSION/r8-$R8_VERSION.jar
R8_SHA=748ab0ef66e85b54cec5ad83d168999db9e3dad8c8f63170e836eff195cbd09b
# MuPDF viewer 1.28.5a (versionCode 270), F-Droid's build.
MUPDF_URL=https://f-droid.org/repo/com.artifex.mupdf.viewer.app_270.apk
MUPDF_SHA=18c1f0b47d89870ddbf3b93d4f4d444e479c686377c696ef54dbe0e73a7b0a0e
# Vanilla 4.2.4 (versionCode 50009) and Square Chess 1.9.0 (versionCode 21), F-Droid's builds.
CUTECALC_APK=com.sosauce.cutecalc_50009.apk
CUTECALC_SHA=14a3c56381d2d2d5bf5ad1db53702f4b3e89a07f1bd97701506204be47973074
SQUARECHESS_APK=com.dataespresso.squarechess_21.apk
SQUARECHESS_SHA=711f30dd736655b398893f85f4cdc19a01963db6236b35f63122f1b239f4539d
CROSSWORDS_APK=org.eehouse.android.xw4_204.apk
CROSSWORDS_SHA=b8b638dc09927c86d0a8d3fa43efbf560be1a1e0d83926541add58432c7bf3e6
GODROID_APK=com.samthegliderpilot.godroid_23.apk
GODROID_SHA=e44d68acb2c357aa5ec6df11458f133667166636589d4f71b72af2b4ebf41c6d

usage() { sed -n '2,26p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
[ $# -ge 1 ] || usage
OUT=$1; shift
WANT_GMS=0; WANT_MICROG=0; WANT_R8=0; WANT_WEBVIEW2=0; WANT_MUPDF=0; WANT_ARM64_APPS=0
for a in "$@"; do
  case $a in
    --gms) WANT_GMS=1 ;;
    --microg) WANT_MICROG=1 ;;
    --r8) WANT_R8=1 ;;
    --webview2) WANT_WEBVIEW2=1 ;;
    --mupdf) WANT_MUPDF=1 ;;
    --arm64-apps) WANT_MUPDF=1; WANT_ARM64_APPS=1 ;;
    *) usage ;;
  esac
done
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
read -r -a CLI <<< "${AA_CLI:-build/apps/cli/anyandroid.exe}"
# Under Windows (MSYS2, Git Bash): a Windows path for the output, and no automatic conversion of
# the arguments, which turned the image's paths (/system/...) into C:/Program Files/Git/system/...
if [ "${CLI[0]}" != wine ] && command -v cygpath > /dev/null; then
  OUT=$(cygpath -m "$OUT")
  export MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*'
fi

# Path as the CLI sees it (Wine maps / to Z:).
cli_path() { if [ "${CLI[0]}" = wine ]; then echo "Z:$1"; else echo "$1"; fi; }
aa() { "${CLI[@]}" "$@"; }

fetch() {  # fetch <url> <file> <sha256>
  local url=$1 file=$2 sha=$3
  if [ -f "$file" ] && echo "$sha  $file" | sha256sum -c --status; then return; fi
  for i in 1 2 3 4 5; do
    curl -fsS -C - --retry 3 -o "$file" "$url" && break
    sleep $((i * 4))
  done
  echo "$sha  $file" | sha256sum -c --quiet || { echo "empreinte invalide : $file" >&2; exit 1; }
}

gsi() {  # gsi <zip> <sha> <dir>: downloads, keeps system.img + build.prop, drops the zip
  local zip=$1 sha=$2 dir=$3
  [ -f "$dir/system.img" ] && return
  fetch "$GSI_BASE/$zip" "$OUT/$zip" "$sha"
  mkdir -p "$dir"
  unzip -o -q "$OUT/$zip" system.img build.prop -d "$dir"
  rm -f "$OUT/$zip"
}

echo "== GSI AOSP x86_64 (Android 17)"
gsi "$AOSP_ZIP" "$AOSP_SHA" "$OUT/aosp17"
if [ ! -f "$OUT/libcore17/bootclasspath.txt" ]; then
  aa image bootclasspath "$(cli_path "$OUT/aosp17/system.img")" --output "$(cli_path "$OUT/libcore17")"
fi

if [ $WANT_GMS = 1 ]; then
  echo "== GSI GMS x86_64 (Android 17) et GApps"
  gsi "$GMS_ZIP" "$GMS_SHA" "$OUT/gms17"
  img=$(cli_path "$OUT/gms17/system.img")
  mkdir -p "$OUT/gapps17"
  for d in /system/product/priv-app/PrebuiltGmsCore /system/product/priv-app/Phonesky \
           /system/system_ext/priv-app/GoogleServicesFramework /system/product/priv-app/ConfigUpdater \
           /system/product/app/GoogleCalendarSyncAdapter /system/product/app/GoogleContacts; do
    for f in $(aa image ls "$img" "$d" | awk '$1 == "-" { print $NF }' | tr -d '\r'); do
      aa image cat "$img" "$d/$f" --output "$(cli_path "$OUT/gapps17/$f")" > /dev/null
    done
  done
  for d in /system/product/etc/permissions /system/product/etc/sysconfig \
           /system/product/etc/default-permissions /system/system_ext/etc/permissions; do
    dest="$OUT/gapps17/etc${d#/system}"
    mkdir -p "$dest"
    for f in $(aa image ls "$img" "$d" | awk '$1 == "-" { print $NF }' | tr -d '\r'); do
      aa image cat "$img" "$d/$f" --output "$(cli_path "$dest/$f")" > /dev/null
    done
  done
fi

if [ $WANT_MICROG = 1 ]; then
  echo "== microG (dépôt F-Droid officiel)"
  mkdir -p "$OUT/microg"
  curl -fsS -o "$OUT/microg/index-v1.jar" "$MICROG_REPO/index-v1.jar"
  python3 - "$OUT/microg" "$MICROG_REPO" <<'EOF'
import hashlib, json, os, sys, urllib.request, zipfile
out, repo = sys.argv[1], sys.argv[2]
index = json.loads(zipfile.ZipFile(os.path.join(out, "index-v1.jar")).read("index-v1.json"))
for pkg, versions in index["packages"].items():
    v = max(versions, key=lambda x: x.get("versionCode", 0))
    path = os.path.join(out, v["apkName"])
    if not os.path.exists(path) or hashlib.sha256(open(path, "rb").read()).hexdigest() != v["hash"]:
        urllib.request.urlretrieve(f"{repo}/{v['apkName']}", path)
    ok = hashlib.sha256(open(path, "rb").read()).hexdigest() == v["hash"]
    print(f"{v['apkName']} : {'ok' if ok else 'EMPREINTE INVALIDE'}")
    if not ok:
        sys.exit(1)
EOF
fi

if [ $WANT_R8 = 1 ]; then
  echo "== R8/D8 $R8_VERSION (Google Maven)"
  mkdir -p "$OUT/tools"
  fetch "$R8_URL" "$OUT/tools/r8-$R8_VERSION.jar" "$R8_SHA"
fi

if [ $WANT_WEBVIEW2 = 1 ]; then
  echo "== WebView2 $WEBVIEW2_VERSION (nuget.org)"
  mkdir -p "$OUT/tools/webview2"
  fetch "$WEBVIEW2_URL" "$OUT/tools/webview2/webview2-$WEBVIEW2_VERSION.nupkg" "$WEBVIEW2_SHA"
  unzip -o -q -j "$OUT/tools/webview2/webview2-$WEBVIEW2_VERSION.nupkg" build/native/x64/WebView2Loader.dll -d "$OUT/tools/webview2"
  echo "$WEBVIEW2_LOADER_SHA  $OUT/tools/webview2/WebView2Loader.dll" | sha256sum -c --quiet
fi

if [ $WANT_MUPDF = 1 ]; then
  echo "== MuPDF viewer (f-droid.org)"
  mkdir -p "$OUT/apps"
  fetch "$MUPDF_URL" "$OUT/apps/mupdf-270.apk" "$MUPDF_SHA"
fi
if [ $WANT_ARM64_APPS = 1 ]; then
  echo "== Vanilla, Square Chess, CrossWords, GoDroid (f-droid.org)"
  fetch "https://f-droid.org/repo/$CUTECALC_APK" "$OUT/apps/$CUTECALC_APK" "$CUTECALC_SHA"
  fetch "https://f-droid.org/repo/$SQUARECHESS_APK" "$OUT/apps/$SQUARECHESS_APK" "$SQUARECHESS_SHA"
  fetch "https://f-droid.org/repo/$CROSSWORDS_APK" "$OUT/apps/$CROSSWORDS_APK" "$CROSSWORDS_SHA"
  fetch "https://f-droid.org/repo/$GODROID_APK" "$OUT/apps/$GODROID_APK" "$GODROID_SHA"
fi

echo "Terminé : $OUT"
echo "Tests G2/G3 : cmake -S . -B build -DAA_LIBCORE_DIR=$OUT/libcore17 -DAA_SYSTEM_IMAGE=$OUT/aosp17/system.img"
[ $WANT_WEBVIEW2 = 1 ] && echo "WebView (ADR-010) : ajouter -DAA_WEBVIEW2_LOADER=$OUT/tools/webview2/WebView2Loader.dll"
[ $WANT_MUPDF = 1 ] && echo "ARM64 (ADR-013 A5) : ajouter -DAA_ARM64=ON -DAA_MUPDF_APK=$OUT/apps/mupdf-270.apk"
[ $WANT_R8 = 1 ] && echo "Code d'hôte Java : ajouter -DAA_R8_JAR=$OUT/tools/r8-$R8_VERSION.jar (JDK >= 17 requis)"
