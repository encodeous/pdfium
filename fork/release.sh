#!/bin/zsh
# Publishes the release that a pushed tag chromium-<branch>-<n> names, as a GitHub release of encodeous/pdfium (the
# upstream branch number and our build number on it, from 1). The release workflow (.github/workflows/release.yml)
# runs it with the builds of fork/build.sh and fork/build-linux.py in one dist/. See fork/README.md.
#
#   fork/release.sh --tag <tag> [--dist <dir>]
#
#   --tag <tag>      the pushed tag to publish
#   --dist <dir>     the builds' dist/ (default: ../dist next to this checkout)
#
# It checks that each archive matches its checksum and that both builds are of the tagged commit, a committed tree
# that extends fork/chromium-<branch>, creates the release with the zips (dynamic and static), their checksums,
# LICENSES.txt, BUILD_INFO and the Linux archives, and moves main to the release: a merge of the previous main and
# the release commit, with fork/README.md as the top-level README.md.
set -euo pipefail
SRC=${0:A:h:h}
REPO=encodeous/pdfium
source ${0:A:h}/UPSTREAM
NUM=${BRANCH#chromium/}
OURS=fork/chromium-$NUM
dist=${SRC:h}/dist tag=
while (( $# )); do
  case $1 in
    --dist) dist=${2:A}; shift 2 ;;
    --tag) tag=$2; shift 2 ;;
    *) print -u2 "usage: fork/release.sh --tag <tag> [--dist <dir>]"; exit 2 ;;
  esac
done
die() { print -ru2 -- "release: $*"; exit 1; }
g() { git -C $SRC "$@"; }
[[ $tag =~ ^chromium-$NUM-[0-9]+$ ]] || die "the tag must be chromium-$NUM-<n>, not '$tag'"

zip=$dist/PDFium.xcframework.zip
static=$dist/PDFium-static.xcframework.zip
linux=($dist/pdfium-linux-x64.tgz $dist/pdfium-linux-x64-static.tgz $dist/pdfium-linux-arm64.tgz
  $dist/pdfium-linux-arm64-static.tgz $dist/pdfium-wasm32.tgz)
for f in $zip $zip.sha256 $static $static.sha256 $dist/LICENSES.txt $dist/BUILD_INFO $linux ${^linux}.sha256 $dist/BUILD_INFO.linux; do
  [[ -f $f ]] || die "$f is missing"
done
for f in $zip $static $linux; do
  [[ $(shasum -a 256 $f | cut -d' ' -f1) == $(cut -d' ' -f1 $f.sha256) ]] || die "$f doesn't match its .sha256"
done
sha=$(cut -d' ' -f1 $zip.sha256)
commit=$(awk '/^commit:/{print $2; exit}' $dist/BUILD_INFO)
grep -q '^commit:.*uncommitted' $dist/BUILD_INFO $dist/BUILD_INFO.linux && die "the build has uncommitted changes"
[[ $(awk '/^commit:/{print $2; exit}' $dist/BUILD_INFO.linux) == $commit ]] || die "the Linux build isn't of $commit"
g cat-file -e "$commit^{commit}" 2>/dev/null || die "commit $commit isn't in this repository"
g fetch -q origin main $OURS 2>/dev/null || g fetch -q origin main
if g rev-parse -q --verify refs/remotes/origin/$OURS >/dev/null; then
  g merge-base --is-ancestor origin/$OURS $commit || die "$commit doesn't extend origin/$OURS"
fi
g merge-base --is-ancestor $COMMIT $commit || die "$commit isn't based on $BRANCH at $COMMIT"
[[ $(g rev-parse "$tag^{commit}") == $commit ]] || die "the build is of $commit, not of $tag"

notes=$(mktemp)
{
  print "PDFium: upstream \`$BRANCH\` (Chrome $MILESTONE) at [\`${COMMIT:0:12}\`](https://pdfium.googlesource.com/pdfium/+/$COMMIT), plus our changes:"
  print
  g log --reverse --format="- [\`%h\`](https://github.com/$REPO/commit/%H) %s" $COMMIT..$commit -- . ':!fork' ':!.github'
  print
  print "Built from [\`${commit:0:12}\`](https://github.com/$REPO/commit/$commit) on \`$OURS\` with \`fork/build.sh\`."
  print
  print "**PDFium.xcframework.zip**: SHA-256 \`$sha\`"
  print
  print "Dynamic \`PDFium.framework\` for macOS (arm64 + x86_64), iOS (arm64) and the iOS Simulator (arm64), with the public headers, a module map (\`import PDFium\`) and the licences."
  print
  print "**PDFium-static.xcframework.zip**: SHA-256 \`$(cut -d' ' -f1 $static.sha256)\`"
  print
  print "Static \`libpdfium.a\` for the same platforms, with Chromium's libc++ inside, the public headers and the licences."
  print
  print "**pdfium-linux-x64.tgz** (\`fork/build-linux.py\`; \`lib/libpdfium.so\`, \`include/\`, the licences): SHA-256 \`$(cut -d' ' -f1 $dist/pdfium-linux-x64.tgz.sha256)\`"
  print
  print "**pdfium-linux-x64-static.tgz** (the same with \`lib/libpdfium.a\`, Chromium's libc++ inside): SHA-256 \`$(cut -d' ' -f1 $dist/pdfium-linux-x64-static.tgz.sha256)\`"
  print
  print "**pdfium-linux-arm64.tgz** and **pdfium-linux-arm64-static.tgz** (the same for Linux arm64): SHA-256 \`$(cut -d' ' -f1 $dist/pdfium-linux-arm64.tgz.sha256)\` and \`$(cut -d' ' -f1 $dist/pdfium-linux-arm64-static.tgz.sha256)\`"
  print
  print "**pdfium-wasm32.tgz** (the same with \`lib/libpdfium.a\` for wasm32-wasip1, which links the libc and libc++ of wasi-sdk 34): SHA-256 \`$(cut -d' ' -f1 $dist/pdfium-wasm32.tgz.sha256)\`"
  print
  print '```'
  sed -n '/^version:/,$p' $dist/BUILD_INFO
  print '```'
  print
  # The components and licences: the LICENSES list of the build.sh that made the build.
  print "Licences (full texts in \`LICENSES.txt\`, and in the zip's \`licenses/\` and each framework's resources):"
  print
  g show "${commit}:fork/build.sh" | sed -nE 's/^  "[^|]*\|[^|]*\|([^|]*)\|([^"]*)"$/- \1: \2/p'
} > $notes

print "release $tag: $commit, $zip ($sha)"
gh release create $tag -R $REPO --verify-tag --title $tag --notes-file $notes \
  $zip $zip.sha256 $static $static.sha256 $dist/LICENSES.txt $dist/BUILD_INFO $linux ${^linux}.sha256
rm -f $notes

# main follows the latest release: its tree, with our README on top.
old=$(g rev-parse origin/main)
idx=$(mktemp -u)
GIT_INDEX_FILE=$idx g read-tree $commit
GIT_INDEX_FILE=$idx g update-index --cacheinfo 100644,$(g rev-parse "${commit}:fork/README.md"),README.md
tree=$(GIT_INDEX_FILE=$idx g write-tree)
rm -f $idx
if [[ $tree != $(g rev-parse "$old^{tree}") ]]; then
  new=$(g commit-tree $tree -p $old -p $commit -m "Release $tag")
  g push -q origin "${new}:refs/heads/main"
  print "main: $new"
fi

print "https://github.com/$REPO/releases/tag/$tag"
