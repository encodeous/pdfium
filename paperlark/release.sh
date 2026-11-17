#!/bin/zsh
# Publishes a build from paperlark/build.sh as a GitHub release of encodeous/pdfium, named chromium-<branch>-<n>
# (the upstream branch number and our build number on it, from 1). Run it where gh is logged in and this
# repository can be pushed, with the build's dist/ copied there. See paperlark/README.md.
#
#   paperlark/release.sh [--dist <dir>] [--number <n>] [--seed <host>]… [--dry-run]
#
#   --dist <dir>     build.sh's dist/ (default: ../dist next to this checkout)
#   --number <n>     the build number (default: one more than the last chromium-<branch>-* tag)
#   --seed <host>    also copy the zip into that Mac's Paperlark download cache
#                    (~/Library/Caches/paperlark/pdfium/<sha256>.zip), so Paperlark's scripts/fetch-pdfium.sh finds it
#                    without downloading; "local" seeds this Mac. Repeatable.
#   --dry-run        check everything and print the release notes; push and publish nothing
#
# It checks that each archive matches its checksum and that the build is of a committed tree on
# paperlark/chromium-<branch>, tags that commit, pushes the branch and the tag, creates the release with the zips
# (dynamic and static), their checksums, LICENSES.txt, BUILD_INFO and the Linux archives when they are there, and
# moves main to the release: a merge of the previous main and the release commit, with paperlark/README.md as the
# top-level README.md.
set -euo pipefail
SRC=${0:A:h:h}
REPO=encodeous/pdfium
source ${0:A:h}/UPSTREAM
NUM=${BRANCH#chromium/}
OURS=paperlark/chromium-$NUM
dist=${SRC:h}/dist number= dry=0 seeds=()
while (( $# )); do
  case $1 in
    --dist) dist=${2:A}; shift 2 ;;
    --number) number=$2; shift 2 ;;
    --seed) seeds+=($2); shift 2 ;;
    --dry-run) dry=1; shift ;;
    *) print -u2 "usage: paperlark/release.sh [--dist <dir>] [--number <n>] [--seed <host>]… [--dry-run]"; exit 2 ;;
  esac
done
die() { print -ru2 -- "release: $*"; exit 1; }
g() { git -C $SRC "$@"; }

zip=$dist/PDFium.xcframework.zip
static=$dist/PDFium-static.xcframework.zip
for f in $zip $zip.sha256 $static $static.sha256 $dist/LICENSES.txt $dist/BUILD_INFO; do
  [[ -f $f ]] || die "$f is missing (paperlark/build.sh build)"
done
# The Linux build (paperlark/build-linux.py), when its dist/ files were copied beside the Apple ones.
linux=()
if [[ -f $dist/pdfium-linux-x64.tgz ]]; then linux=($dist/pdfium-linux-x64.tgz $dist/pdfium-linux-x64-static.tgz); fi
for f in $static $linux; do
  [[ $(shasum -a 256 $f | cut -d' ' -f1) == $(cut -d' ' -f1 $f.sha256) ]] || die "$f doesn't match its .sha256"
done
sha=$(shasum -a 256 $zip | cut -d' ' -f1)
[[ $sha == $(cut -d' ' -f1 $zip.sha256) ]] || die "$zip doesn't match its .sha256"
commit=$(awk '/^commit:/{print $2; exit}' $dist/BUILD_INFO)
grep -q '^commit:.*uncommitted' $dist/BUILD_INFO && die "the build has uncommitted changes"
g cat-file -e "$commit^{commit}" 2>/dev/null || die "commit $commit isn't in this repository"
g fetch -q origin main $OURS 2>/dev/null || g fetch -q origin main
if g rev-parse -q --verify refs/remotes/origin/$OURS >/dev/null; then
  g merge-base --is-ancestor origin/$OURS $commit || die "$commit doesn't extend origin/$OURS"
fi
g merge-base --is-ancestor $COMMIT $commit || die "$commit isn't based on $BRANCH at $COMMIT"

if [[ -z $number ]]; then
  last=$(g ls-remote --tags origin "refs/tags/chromium-$NUM-*" | sed -E 's|.*/chromium-[0-9]+-([0-9]+)(\^\{\})?$|\1|' | sort -n | tail -1)
  number=$(( ${last:-0} + 1 ))
fi
tag=chromium-$NUM-$number

notes=$(mktemp)
{
  print "PDFium for Paperlark: upstream \`$BRANCH\` (Chrome $MILESTONE) at [\`${COMMIT:0:12}\`](https://pdfium.googlesource.com/pdfium/+/$COMMIT), plus our changes:"
  print
  g log --reverse --format="- [\`%h\`](https://github.com/$REPO/commit/%H) %s" $COMMIT..$commit -- . ':!paperlark'
  print
  print "Built from [\`${commit:0:12}\`](https://github.com/$REPO/commit/$commit) on \`$OURS\` with \`paperlark/build.sh\`."
  print
  print "**PDFium.xcframework.zip**: SHA-256 \`$sha\`"
  print
  print "Dynamic \`PDFium.framework\` for macOS (arm64 + x86_64), iOS (arm64) and the iOS Simulator (arm64), with the public headers, a module map (\`import PDFium\`) and the licences."
  print
  print "**PDFium-static.xcframework.zip**: SHA-256 \`$(cut -d' ' -f1 $static.sha256)\`"
  print
  print "Static \`libpdfium.a\` for the same platforms, with Chromium's libc++ inside, the public headers and the licences."
  if (( ${#linux} )); then
    print
    print "**pdfium-linux-x64.tgz** (\`paperlark/build-linux.py\`; \`lib/libpdfium.so\`, \`include/\`, the licences): SHA-256 \`$(cut -d' ' -f1 $dist/pdfium-linux-x64.tgz.sha256)\`"
    print
    print "**pdfium-linux-x64-static.tgz** (the same with \`lib/libpdfium.a\`, Chromium's libc++ inside): SHA-256 \`$(cut -d' ' -f1 $dist/pdfium-linux-x64-static.tgz.sha256)\`"
  fi
  print
  print '```'
  sed -n '/^version:/,$p' $dist/BUILD_INFO
  print '```'
  print
  # The components and licences: the LICENSES list of the build.sh that made the build.
  print "Licences (full texts in \`LICENSES.txt\`, and in the zip's \`licenses/\` and each framework's resources):"
  print
  g show "${commit}:paperlark/build.sh" | sed -nE 's/^  "[^|]*\|[^|]*\|([^|]*)\|([^"]*)"$/- \1: \2/p'
} > $notes

print "release $tag: $commit, $zip ($sha)"
if (( dry )); then
  cat $notes
  print "(dry run: nothing pushed or published)"
  rm -f $notes
  exit 0
fi

g tag -a $tag $commit -m "PDFium for Paperlark $tag ($BRANCH at ${COMMIT:0:12}, build $number)"
g push -q origin "${commit}:refs/heads/$OURS" "refs/tags/$tag"
if (( ${#linux} )); then
  [[ $(awk '/^commit:/{print $2; exit}' $dist/BUILD_INFO.linux) == $commit ]] || die "the Linux build isn't of $commit"
fi
gh release create $tag -R $REPO --verify-tag --title $tag --notes-file $notes \
  $zip $zip.sha256 $static $static.sha256 $dist/LICENSES.txt $dist/BUILD_INFO $linux ${^linux}.sha256
rm -f $notes

# main follows the latest release: its tree, with our README on top.
old=$(g rev-parse origin/main)
idx=$(mktemp -u)
GIT_INDEX_FILE=$idx g read-tree $commit
GIT_INDEX_FILE=$idx g update-index --cacheinfo 100644,$(g rev-parse "${commit}:paperlark/README.md"),README.md
tree=$(GIT_INDEX_FILE=$idx g write-tree)
rm -f $idx
if [[ $tree != $(g rev-parse "$old^{tree}") ]]; then
  new=$(g commit-tree $tree -p $old -p $commit -m "Release $tag")
  g push -q origin "${new}:refs/heads/main"
  print "main: $new"
fi

for host in $seeds; do
  if [[ $host == local ]]; then
    mkdir -p ~/Library/Caches/paperlark/pdfium && cp $zip ~/Library/Caches/paperlark/pdfium/$sha.zip
  else
    ssh $host 'mkdir -p ~/Library/Caches/paperlark/pdfium'
    scp -q $zip "$host:Library/Caches/paperlark/pdfium/$sha.zip"
    [[ $(ssh $host "shasum -a 256 ~/Library/Caches/paperlark/pdfium/$sha.zip" | cut -d' ' -f1) == $sha ]] || die "seeding $host failed"
  fi
  print "seeded $host"
done
print "https://github.com/$REPO/releases/tag/$tag"
