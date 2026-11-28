#!/bin/zsh
# Builds Paperlark's PDFium from this checkout for macOS (arm64 + x86_64), iOS (arm64) and the iOS Simulator (arm64),
# and packages it as PDFium.xcframework (dynamic frameworks with the public headers, a module map and the licences)
# and PDFium-static.xcframework (static libraries, libpdfium.a with Chromium's libc++ inside, and the public headers),
# each zipped with its SHA-256. Paperlark's scripts/fetch-pdfium.sh pins and unpacks the zips. See paperlark/README.md.
#
#   paperlark/build.sh sync                   depot_tools, .gclient and PDFium's DEPS (network). Never touches this
#                                          checkout itself: it builds whatever is checked out.
#   paperlark/build.sh build [<platform>…]    compile mac-arm64 mac-x64 ios-device-arm64 ios-simulator-arm64 (default
#                                          all four) and, when all four are built, package them into dist/
#   paperlark/build.sh all                    sync, then build
#   paperlark/build.sh unittests [<filter>]   build and run PDFium's pdfium_unittests (mac-arm64; gtest filter)
#
# Layout: this checkout must be a directory named "pdfium" (the gclient solution). Its parent is the gclient root,
# which holds everything else:
#
#   <root>/.gclient          written by sync
#   <root>/depot_tools/      cloned by sync when missing ($DEPOT_TOOLS overrides)
#   <root>/pdfium/           this repository; DEPS checks out third_party/, buildtools/ etc. inside it
#   <root>/pdfium/out/<p>/   ninja output (in the tree, as PDFium expects: its unit tests find testing/ from there)
#   <root>/dist/             PDFium.xcframework.zip, PDFium-static.xcframework.zip, their .sha256, LICENSES.txt,
#                            BUILD_INFO
#
# Sources: this repository, plus what PDFium's DEPS pins (third-party code from chromium.googlesource.com; Clang,
# gn, ninja and test fonts from Google's CIPD and storage buckets, each pinned by hash). Needs Xcode and about
# 5 GB of disk. On a Mac mini M4 the first sync takes about 2 minutes and a clean build of all four platforms
# about 4. Paperlark builds only on its build Mac: this refuses to run unless PAPERLARK_BUILD_HOST=none (Paperlark's
# scripts/remote.sh sets it there) or PDFIUM_BUILD_HERE=1.
set -euo pipefail
SRC=${0:A:h:h}
ROOT=${SRC:h}
OUT=$SRC/out
DIST=$ROOT/dist
DEPOT_TOOLS=${DEPOT_TOOLS:-$ROOT/depot_tools}
REPO_URL=https://github.com/encodeous/pdfium.git
source ${0:A:h}/UPSTREAM
OURS=paperlark/chromium-${BRANCH#chromium/}
ALL=(mac-arm64 mac-x64 ios-device-arm64 ios-simulator-arm64)
# The minimum OS versions Paperlark supports.
MACOS_MIN=13.0
IOS_MIN=17.0

export PATH=$DEPOT_TOOLS:$PATH
# depot_tools reports usage to Google unless told not to; git must never wait for a password.
export DEPOT_TOOLS_METRICS=0 GCLIENT_SUPPRESS_GIT_VERSION_WARNING=1 GIT_TERMINAL_PROMPT=0

log() { print -r -- "build: $*"; }
die() { print -ru2 -- "build: $*"; exit 1; }

[[ ${SRC:t} == pdfium ]] || die "the checkout must be a directory named pdfium (the gclient solution), not ${SRC:t}"
if [[ ${PAPERLARK_BUILD_HOST:-} != none && -z ${PDFIUM_BUILD_HERE:-} ]]; then
  die "run it on the build Mac (PAPERLARK_BUILD_HOST=none or PDFIUM_BUILD_HERE=1 there)"
fi

sync() {
  if [[ ! -d $DEPOT_TOOLS ]]; then
    git clone --depth 1 https://chromium.googlesource.com/chromium/tools/depot_tools.git $DEPOT_TOOLS
  fi
  # Unmanaged: gclient clones the solution if it is missing, but never fetches or resets an existing checkout.
  cat > $ROOT/.gclient <<GCLIENT
solutions = [{
  "name": "pdfium",
  "url": "$REPO_URL@refs/heads/$OURS",
  "managed": False,
  "custom_deps": {},
  "custom_vars": {"checkout_configuration": "minimal"},
}]
target_os = ["mac", "ios"]
GCLIENT
  local head=$(git -C $SRC rev-parse HEAD)
  (cd $ROOT && gclient sync --no-history --shallow --force --reset -D)
  [[ $(git -C $SRC rev-parse HEAD) == $head ]] || die "gclient moved the checkout from $head"
  log "DEPS synced for $(git -C $SRC rev-parse --short HEAD)"
}

# gn args: pdfium-binaries' release configuration (AGG rendering with Core Graphics glyphs; no V8, XFA or Skia),
# plus the platform's.
args_for() {
  local p=$1
  local -a a=(
    'is_debug=false' 'is_component_build=false' 'pdf_is_standalone=true' 'pdf_enable_v8=false'
    'pdf_enable_xfa=false' 'pdf_use_partition_alloc=false' 'clang_use_chrome_plugins=false'
    'treat_warnings_as_errors=false' 'symbol_level=0'
    # Xcode's linker: the pinned Clang's lld can't read the macOS/iOS 27 SDKs' .tbd files (their arm64e.x1
    # targets). Drop it once the branch's Clang knows them.
    'use_lld=false'
  )
  case $p in
    mac-arm64) a+=('target_os="mac"' 'target_cpu="arm64"' "mac_deployment_target=\"$MACOS_MIN\"") ;;
    mac-x64) a+=('target_os="mac"' 'target_cpu="x64"' "mac_deployment_target=\"$MACOS_MIN\"") ;;
    # use_blink: third_party/libjpeg_turbo/BUILD.gn asserts it on iOS (nothing from Blink is built).
    ios-device-arm64) a+=('target_os="ios"' 'target_cpu="arm64"' 'target_environment="device"'
                         "ios_deployment_target=\"$IOS_MIN\"" 'ios_enable_code_signing=false' 'use_blink=true') ;;
    ios-simulator-arm64) a+=('target_os="ios"' 'target_cpu="arm64"' 'target_environment="simulator"'
                            "ios_deployment_target=\"$IOS_MIN\"" 'ios_enable_code_signing=false' 'use_blink=true') ;;
    *) die "unknown platform $p (${ALL[*]})" ;;
  esac
  print -r -- ${(j: :)a}
}

# compile <platform> <target>…
compile() {
  local p=$1 out=$OUT/$1; shift
  log "$p: gn gen"
  (cd $SRC && gn gen $out --args="$(args_for $p)")
  local t0=$SECONDS
  $SRC/third_party/ninja/ninja -C $out "$@"
  log "$p: $* in $(( SECONDS - t0 )) s"
}

# The licences of PDFium and of the third-party code compiled into it: file in licenses/|source|name|licence.
# What is compiled in: `gn desc out/<platform> //:pdfium deps --all` (third_party, buildtools/third_party). Check it
# on every roll.
LICENSES=(
  "pdfium.txt|LICENSE|PDFium|BSD 3-Clause"
  "abseil.txt|third_party/abseil-cpp/LICENSE|Abseil|Apache License 2.0"
  "agg23.txt|third_party/agg23/copying|Anti-Grain Geometry 2.3|AGG licence"
  "dragonbox.txt|third_party/dragonbox/src/LICENSE-Apache2-LLVM|Dragonbox|Apache License 2.0 with LLVM Exceptions, or Boost Software License 1.0"
  "dragonbox-boost.txt|third_party/dragonbox/src/LICENSE-Boost|Dragonbox (Boost Software License)|Boost Software License 1.0"
  "fast_float.txt|third_party/fast_float/src/LICENSE-MIT|fast_float|MIT"
  "freetype.txt|third_party/freetype/src/docs/FTL.TXT|FreeType|The FreeType Project License"
  "harfbuzz.txt|third_party/harfbuzz/src/COPYING|HarfBuzz|Old MIT licence"
  "highway.txt|third_party/highway/src/LICENSE|Highway|Apache License 2.0, or BSD 3-Clause"
  "icu.txt|third_party/icu/LICENSE|ICU|Unicode License V3"
  "lcms.txt|third_party/lcms/src/LICENSE|Little CMS|MIT"
  "libjpeg_turbo.md|third_party/libjpeg_turbo/LICENSE.md|libjpeg-turbo|IJG and BSD 3-Clause"
  "libjpeg_turbo.ijg|third_party/libjpeg_turbo/README.ijg|libjpeg (Independent JPEG Group)|IJG licence"
  "libopenjpeg.txt|third_party/libopenjpeg/src/LICENSE|OpenJPEG|BSD 2-Clause"
  "libyuv.txt|third_party/libyuv/LICENSE|libyuv|BSD 3-Clause"
  "libyuv-patents.txt|third_party/libyuv/PATENTS|libyuv (patent grant)|Additional IP rights grant"
  "libcxx.txt|third_party/libc++/src/LICENSE.TXT|LLVM libc++|Apache License 2.0 with LLVM Exceptions"
  "libcxxabi.txt|third_party/libc++abi/src/LICENSE.TXT|LLVM libc++abi|Apache License 2.0 with LLVM Exceptions"
  "llvm-libc.txt|third_party/llvm-libc/src/LICENSE.TXT|LLVM libc|Apache License 2.0 with LLVM Exceptions"
  "zlib.txt|third_party/zlib/LICENSE|zlib|zlib licence"
)

licenses() {
  local d=$1 entry file from name licence
  mkdir -p $d
  for entry in $LICENSES; do
    IFS='|' read -r file from name licence <<< "$entry"
    cp $SRC/$from $d/$file
  done
}

# All licences in one text file (a release asset).
licenses_txt() {
  local entry file from name licence
  print "Each library of Paperlark's PDFium ($REPO_URL) contains the following software."
  for entry in $LICENSES; do
    IFS='|' read -r file from name licence <<< "$entry"
    print "\n================================================================================"
    print "$name ($licence)"
    print "================================================================================\n"
    cat $SRC/$from
  done
}

# make_framework <macos|ios> <out dir> <CFBundleSupportedPlatforms> <min-OS key> <min OS> <dylib>…
# PDFium.framework around libpdfium.dylib (several dylibs are merged into one universal binary). macOS frameworks
# are versioned bundles, iOS ones flat. Signed ad hoc; apps sign the embedded copy again with their identity.
make_framework() {
  local layout=$1 out=$2 platform=$3 minkey=$4 minos=$5; shift 5
  local fw=$out/PDFium.framework root resources binary install_name h
  mkdir -p $fw
  if [[ $layout == macos ]]; then
    root=$fw/Versions/A; resources=$root/Resources; binary=$root/PDFium
    install_name=@rpath/PDFium.framework/Versions/A/PDFium
    mkdir -p $root/Headers $root/Modules $resources
    ln -s A $fw/Versions/Current
    for link in PDFium Headers Modules Resources; do ln -s Versions/Current/$link $fw/$link; done
  else
    root=$fw; resources=$fw; binary=$fw/PDFium
    install_name=@rpath/PDFium.framework/PDFium
    mkdir -p $root/Headers $root/Modules
  fi
  if (( $# > 1 )); then lipo -create "$@" -output $binary; else cp "$1" $binary; fi
  chmod 755 $binary
  install_name_tool -id $install_name $binary 2>/dev/null
  # The public C headers, included as <PDFium/…> inside the framework.
  for h in $SRC/public/*.h; do
    sed -E 's/#include "(fpdf[a-z_]*\.h)"/#include <PDFium\/\1>/' $h > $root/Headers/${h:t}
  done
  { print "// Umbrella header of PDFium.framework (generated by paperlark/build.sh)."
    for h in $SRC/public/*.h; do print "#include <PDFium/${h:t}>"; done } > $root/Headers/PDFium.h
  print 'framework module PDFium {\n  umbrella header "PDFium.h"\n  export *\n  module * { export * }\n}' > $root/Modules/module.modulemap
  licenses $resources/licenses
  cat > $resources/Info.plist <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>CFBundleExecutable</key><string>PDFium</string>
  <key>CFBundleIdentifier</key><string>app.paperlark.PDFium</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>PDFium</string>
  <key>CFBundlePackageType</key><string>FMWK</string>
  <key>CFBundleShortVersionString</key><string>$MILESTONE.0.${BRANCH#chromium/}</string>
  <key>CFBundleVersion</key><string>${BRANCH#chromium/}</string>
  <key>CFBundleSupportedPlatforms</key><array><string>$platform</string></array>
  <key>$minkey</key><string>$minos</string>
</dict>
</plist>
PLIST
  codesign --force --sign - $fw 2>/dev/null
}

build_info() {
  local commit=$1 dirty=$2 p
  print "PDFium for Paperlark ($REPO_URL)"
  print "commit: $commit ($(git -C $SRC rev-parse --abbrev-ref HEAD))${dirty:+, with uncommitted changes}"
  print "upstream: $BRANCH at $COMMIT (Chrome $MILESTONE)"
  print "version: $MILESTONE.0.${BRANCH#chromium/}"
  print "changes on top of upstream:"
  git -C $SRC log --reverse --format='  %h %s' $COMMIT..$commit -- . ':!paperlark' ':!.github'
  print "built: $(date -u +%Y-%m-%dT%H:%M:%SZ), $(xcodebuild -version | tr '\n' ' ')(macOS SDK $(xcrun --sdk macosx --show-sdk-version), iOS SDK $(xcrun --sdk iphoneos --show-sdk-version))"
  print "minimum OS: macOS $MACOS_MIN, iOS $IOS_MIN"
  print "gn args:"
  for p in $ALL; do print "  $p: $(args_for $p)"; done
}

# zip_asset <stage> <name>: <name>.zip of <stage>'s <name>, licenses and BUILD_INFO into dist/, with its SHA-256.
zip_asset() {
  local stage=$1 name=$2
  # zip -y keeps the macOS framework's symlinks (and so its signature).
  (cd $stage && zip -qryX $DIST/$name.zip $name licenses BUILD_INFO)
  (cd $DIST && shasum -a 256 $name.zip > $name.zip.sha256)
  log "$DIST/$name.zip ($(stat -f %z $DIST/$name.zip) bytes)"
  log "sha256 $(cut -d' ' -f1 $DIST/$name.zip.sha256)"
}

package() {
  local commit=$1 dirty=$2 work=$DIST/.work stage=$DIST/.stage lib
  rm -rf $DIST && mkdir -p $work $stage
  make_framework macos $work/macos MacOSX LSMinimumSystemVersion $MACOS_MIN $OUT/mac-arm64/libpdfium.dylib $OUT/mac-x64/libpdfium.dylib
  make_framework ios $work/ios iPhoneOS MinimumOSVersion $IOS_MIN $OUT/ios-device-arm64/libpdfium.dylib
  make_framework ios $work/sim iPhoneSimulator MinimumOSVersion $IOS_MIN $OUT/ios-simulator-arm64/libpdfium.dylib
  xcodebuild -create-xcframework -framework $work/macos/PDFium.framework -framework $work/ios/PDFium.framework \
    -framework $work/sim/PDFium.framework -output $stage/PDFium.xcframework >/dev/null
  # The static libraries (pdfium_static in BUILD.gn), one per platform, with the public headers as they are.
  mkdir -p $work/static/macos $work/static/Headers
  cp $SRC/public/*.h $work/static/Headers/
  lipo -create $OUT/mac-arm64/obj/libpdfium.a $OUT/mac-x64/obj/libpdfium.a -output $work/static/macos/libpdfium.a
  local -a libs=()
  for lib in $work/static/macos/libpdfium.a $OUT/{ios-device-arm64,ios-simulator-arm64}/obj/libpdfium.a; do
    libs+=(-library $lib -headers $work/static/Headers)
  done
  xcodebuild -create-xcframework $libs -output $stage/PDFium-static.xcframework >/dev/null
  licenses $stage/licenses
  build_info $commit "$dirty" > $DIST/BUILD_INFO
  cp $DIST/BUILD_INFO $stage/BUILD_INFO
  licenses_txt > $DIST/LICENSES.txt
  zip_asset $stage PDFium.xcframework
  zip_asset $stage PDFium-static.xcframework
  rm -rf $work $stage
}

build() {
  local -a platforms=(${@:-$ALL})
  [[ -f $ROOT/.gclient && -d $SRC/buildtools && -d $SRC/third_party/ninja ]] || die "no DEPS checkout; run paperlark/build.sh sync"
  local commit=$(git -C $SRC rev-parse HEAD) dirty=$(git -C $SRC status --porcelain --untracked-files=no)
  git -C $SRC merge-base --is-ancestor $COMMIT $commit || die "HEAD isn't based on $BRANCH at $COMMIT (paperlark/UPSTREAM)"
  [[ -z $dirty ]] || log "warning: uncommitted changes; the build can't be released"
  for p in $platforms; do compile $p pdfium pdfium_static; done
  if (( ${#platforms} == ${#ALL} )); then
    package $commit "$dirty"
  else
    log "built ${platforms[*]}; build all four to package"
  fi
}

case ${1:-} in
  sync) sync ;;
  build) shift; build "$@" ;;
  all) shift; sync; build "$@" ;;
  unittests) compile mac-arm64 pdfium_unittests; $OUT/mac-arm64/pdfium_unittests --gtest_filter="${2:-*}" ;;
  *) print -u2 "usage: paperlark/build.sh sync | build [<platform>…] | all [<platform>…] | unittests [<filter>]"; exit 2 ;;
esac
