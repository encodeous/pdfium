# PDFium for Paperlark

This is Paperlark's build of [PDFium](https://pdfium.googlesource.com/pdfium/), Google's
PDF library (the one in Chrome). It is PDFium's own repository, with its full history, plus a few changes of ours
as ordinary commits, and the scripts that build and publish the binaries Paperlark links. We don't send these changes
upstream.

## Branches

| Branch | What |
| --- | --- |
| `chromium/<n>` | Upstream's release branches, as they are on pdfium.googlesource.com (only the ones we build on). |
| `upstream/main` | Upstream's `main`, as of the last roll. |
| `paperlark/chromium-<n>` | Upstream `chromium/<n>` plus our commits: our changes to PDFium, then the release tooling (this `paperlark/` directory and `.github/workflows/release.yml`). Releases are built from it. |
| `main` | The latest release: its tree, with this README as the top-level `README.md` (upstream's README is on the other branches). |

Current: **`paperlark/chromium-8127`**, on upstream `chromium/8127` (Chrome 158, the branch Chrome 158.0.8127.37
stable ships) at [`65a1784fbce7`](https://pdfium.googlesource.com/pdfium/+/65a1784fbce7c80d4e3e226f69d56e28de06425b)
(2026-11-13), with M158's merged fixes to the JavaScript runtime's blocking calls.
`paperlark/UPSTREAM` pins the branch and commit.

Our changes, squashed into one commit on top of upstream at each roll (its message gives the details):

1. **Build libpdfium as a shared library that exports the public API.** `pdfium` is a component, so a release build
   makes it a static library with hidden symbols. pdfium-binaries carries the same change.
2. **Read /ToUnicode bfranges that cross a 256-code boundary.** Core Graphics writes them for large CJK subset fonts;
   upstream drops the whole `beginbfrange` block, so the text comes out as raw codes. With a unit test,
   `CPDFToUnicodeMapTest.BFRangeCrossing256Codes`.
3. **Let gn gen for iOS run without `ios_automatically_manage_certs`**, which Chromium's `build/` no longer declares.
4. **Build the Core Graphics platform and its frameworks on iOS** (upstream wires them only for macOS).
5. **Reuse a full-size image decode whatever the bitmap's size.** Upstream decodes an image again on every render
   into a bitmap larger than the image (high-resolution tiles); 1.41× faster transparency tiles in Paperlark, same
   pixels. With a unit test, `CPDFPageImageCacheTest.FullSizeDecodeIsReusedForLargerBitmaps`.
6. **Expose character codes and glyph indices, and glyph paths by index**: `FPDFText_GetCharCode`,
   `FPDFTextObj_CountCharCodes`, `FPDFTextObj_GetCharCode`, `FPDFFont_GetGlyphIndex` and
   `FPDFFont_GetGlyphPathByIndex`, so text can be redrawn as vectors from the glyphs PDFium draws, also ligatures
   and subset CJK glyphs that `FPDFFont_GetGlyphPath`'s Unicode lookup misses. With embedder tests,
   `FPDFTextEmbedderTest.GetCharCode`, `FPDFEditEmbedderTest.GlyphPathsByIndex` and
   `FPDFEditEmbedderTest.TextObjectCharCodes`.
7. **Let fonts no page uses go, and share embedded font programs between fonts.** Upstream keeps every font a
   document has loaded until it closes, each with its own copy of the font program (and on Apple a Core Graphics
   font): a book whose pages each have their own font dictionaries for the same programs grew 4.8 GB in 300 pages.
   `FPDF_ClosePage` now releases the embedded fonts nothing else uses (keeping the most recent within 8 MB of font
   programs), and fonts made from one program share the document's decoded copy. With embedder tests,
   `FPDFViewEmbedderTest.ClosingPagesReleasesTheirFonts` and `RecentlyUsedFontsStayWithinTheBudget`.
8. **Load fonts without their program for text extraction** (`FPDFText_SetTextOnlyFonts`, experimental). Set on a
   document before its pages load, a simple font whose text its dictionary gives on its own (`/Widths`, not symbolic,
   and `/ToUnicode` or a standard named encoding or `/Differences` names the Adobe glyph list knows) skips its
   program: Unicode from the glyph names, each character a box of its width by the font's ascent and descent. Such a
   document can't draw those fonts. Paperlark's indexer reads a 1,360-page book 25 % faster with it; the words are the
   same (where a line breaks, or the order of an equation's subscripts, may differ). With the embedder test
   `FPDFTextEmbedderTest.TextOnlyFonts` and `text_only_fonts.in`.
9. **Build a complete static library too.** `pdfium_static` archives the objects of the shared library and of
   Chromium's libc++ and libc++abi into `obj/libpdfium.a`, in the same `ninja` run from the same objects, so a program
   links PDFium with no shared library and no other C++ runtime. `pdfium` and `pdfium_static` share their deps
   (`pdfium_library_deps`).
10. **Meter the work of PDFium** (`FPDF_SetDefaultWorkLimits`, `FPDF_SetPageWorkLimits`, `FPDF_GetDocumentWork`,
   `FPDFPage_GetWorkLimitExceeded`, experimental). The principle: a meter (`fxcrt::WorkMeter`) is always current
   while PDFium runs for us. It is the process default for work outside a page (the open, the page tree, the outline,
   the sizes), the document's for what the document keeps (parsed objects, object streams, font programs, colour
   profiles), the page's for its load, each render's, and a meter of its own for each API call that parses or draws
   alone (`FPDFText_LoadPage`, `FPDFImageObj_GetBitmap`, `FPDFPageObj_GetRenderedFillPattern`). Every allocation or loop that grows with
   the input passes a count: objects any holder appends (again at each form draw, each tiling cell and Type 3
   character a render draws again), saved states, nested marks, the elements of each array and dictionary the
   parsers make; points, character codes and dash entries; stream bytes after filters (flate, LZW and run-length stop
   before they pass the limit); the decoded bytes of each image at the size in its data (JPX at OpenJPEG's 4 bytes a
   sample, JBIG2 images and their growth, glyph bitmaps, inline images); the pixels of tiling cells, function and mesh
   shadings, and PostScript operators run; and the paths clip states copy. The default and a document check each
   count alone and never stop, and what they count inside a page's scope adds up on the page's meter; a page, a render and a call add up, and past a limit the parse or the render stops at
   the next object. A stop never leaves a part of a result in a cache that outlives its scope: a cut Type 3 glyph,
   glyph bitmap or appearance is not kept, a cut mask fails its image, and the document's own loads run under the
   document's meter, so a page's stop never empties them. A dash phase AGG cannot start (a failed check, or a start
   that never ends) stops too, and a squiggly appearance whose steps add nothing is not made. The page image cache
   keeps no image too large to realize after a trim. With no limit set nothing is counted and PDFium works as
   upstream, apart from the squiggly loop, which no longer hangs. With the embedder tests
   `FPDFViewEmbedderTest.PageWorkLimits` and `PageWorkLimitsLeaveNoPartOfAResult` (`page_work_limits.in`,
   `page_work_reuse.in`).
11. **Map Type 1 glyph names through FreeType on Apple too.** Upstream makes a Core Graphics font for each Type 1 font
   on Apple, and maps its glyph names with it. Paperlark draws with `FPDF_RENDER_NO_NATIVETEXT`, so nothing draws
   with that font, and `CPDF_Type1Font::LoadGlyphMap` now maps the names through FreeType as on the other platforms;
   Apple then picks fallback fonts as Linux does. On an M4, a 300-page file with its own Type 1 font dictionaries on
   each page loads its pages and their text 27-32 % faster (1,800 Core Graphics fonts not made), and a 214-page pdfTeX
   paper 13-18 % faster.

## Building

On a Mac with Xcode and about 5 GB of free disk:

```bash
mkdir pdfium-build && cd pdfium-build
git clone -b paperlark/chromium-8127 https://github.com/encodeous/pdfium.git pdfium   # the directory must be "pdfium"
PDFIUM_BUILD_HERE=1 pdfium/paperlark/build.sh all
```

`build.sh sync` clones depot_tools, writes `.gclient` and runs `gclient sync` for PDFium's DEPS (third-party code
and the toolchain, all from Google, pinned by DEPS); it never touches the checkout itself. `build.sh build` compiles
the checked-out tree for `mac-arm64`, `mac-x64`, `ios-device-arm64` and `ios-simulator-arm64` and packages
`dist/PDFium.xcframework.zip` (with `PDFium.xcframework`, `licenses/` and `BUILD_INFO`),
`dist/PDFium-static.xcframework.zip` (the same with `PDFium-static.xcframework`), their `.sha256`, `LICENSES.txt` and
`BUILD_INFO`. `build.sh unittests [<gtest filter>]` builds and runs PDFium's `pdfium_unittests`
for mac-arm64. Paperlark builds it on its build Mac (mm, `~/pdfium-build`): about 2 minutes for the first sync and
4 for a clean build; a change to one file rebuilds in seconds. The script refuses to run unless
`PDFIUM_BUILD_HERE=1` (or `PAPERLARK_BUILD_HOST=none`, which Paperlark's remote scripts set on the build Mac).

gn args (all platforms): `is_debug=false is_component_build=false pdf_is_standalone=true pdf_enable_v8=false
pdf_enable_xfa=false pdf_use_partition_alloc=false clang_use_chrome_plugins=false treat_warnings_as_errors=false
symbol_level=0 use_lld=false`, so AGG rendering with Core Graphics glyphs and no V8, XFA or Skia, as pdfium-binaries
builds it. Plus `mac_deployment_target="13.0"`, or for iOS `ios_deployment_target="17.0"`,
`target_environment="device"|"simulator"`, `ios_enable_code_signing=false` and `use_blink=true` (libjpeg_turbo's
BUILD.gn asserts it on iOS; nothing from Blink is built). `use_lld=false` uses Xcode's linker: the branch's lld
can't read the macOS/iOS 27 SDK stubs.

The frameworks are signed ad hoc; an app signs its embedded copy with its own identity.

**Linux** (since `chromium-8078-2`, 2026-10-30): `paperlark/build-linux.py all` builds the same checkout for Linux x64 on
a Linux machine, in a gclient root of its own (a root's `.gclient` names one target OS; Paperlark's is pumpkin's
`~/pdfium-roll`), with the gn args above less the Apple ones (`target_os="linux" target_cpu="x64"`, PDFium's own Clang,
lld and Debian sysroot), and packages `dist/pdfium-linux-x64.tgz` (`lib/libpdfium.so`, `include/`, `licenses/`,
`BUILD_INFO`: pdfium-binaries' layout) and `dist/pdfium-linux-x64-static.tgz` (the same with `lib/libpdfium.a`), each
with its `.sha256`, and `BUILD_INFO.linux`. `build-linux.py unittests` runs `pdfium_unittests`. Paperlark's Linux corpus
tests drive it, so they run what the apps ship rather than pdfium-binaries' build of another branch.

### Static libraries

Each build also archives `pdfium_static` (change 9): one `libpdfium.a` per platform that holds all of PDFium, its
third-party code and Chromium's libc++ and libc++abi (in the `std::__Cr` namespace, so it cannot clash with the C++
runtime of the system or of Swift). Its `FPDF*` functions are the API of the shared library, with the same headers.

- **Apple:** `PDFium-static.xcframework` has one library each for macOS (arm64 + x86_64), iOS (arm64) and the iOS
  Simulator (arm64), with the public headers. Link the slice of the target, `-lpdfium` (or add the xcframework to
  the target in Xcode), and the system frameworks that PDFium uses: `CoreFoundation` and `CoreGraphics`, and
  `AppKit` on macOS. No `PDFium.framework` is embedded, signed or loaded, and no `install_name_tool` step is
  needed. A Rust staticlib that links it (`cargo:rustc-link-lib=static=pdfium`) carries PDFium inside, so the app
  links that one archive.
- **Linux:** `lib/libpdfium.a` of `pdfium-linux-x64-static.tgz`. Link `-lpdfium`, `-lm -lpthread` and `-lgcc_s` (the
  unwinder); a Rust program links these already. Nothing else is needed at run time but glibc.

## Releases

Releases are named **`chromium-<n>-<build>`**: the upstream branch number and our build number on it, from 1
(`chromium-8076-1`, `chromium-8076-2` after a change of ours or an upstream fix on the same branch,
`chromium-8085-1` after a roll). The tag points at the commit on `paperlark/chromium-<n>` the release was built from.
Assets: `PDFium.xcframework.zip`, `PDFium-static.xcframework.zip`, their `.sha256`, `LICENSES.txt` and `BUILD_INFO`
(commit, upstream, our changes, toolchain, gn args), and `pdfium-linux-x64.tgz` and `pdfium-linux-x64-static.tgz` with
their `.sha256`, built from the same commit. Paperlark's `scripts/fetch-pdfium.sh` pins a release by tag and SHA-256.

A release is built and published in CI: push its tag, an annotated tag on the commit of `paperlark/chromium-<n>`
to release, and `.github/workflows/release.yml` does the rest. Push the branch first, so the tag extends it:

```bash
git push origin paperlark/chromium-8127
git tag -a chromium-8127-2 paperlark/chromium-8127 -m "PDFium for Paperlark chromium-8127-2 (chromium/8127 at 65a1784fbce7, build 2)"
git push origin chromium-8127-2
gh run watch -R encodeous/pdfium $(gh run list -R encodeous/pdfium -w release -L 1 --json databaseId -q '.[0].databaseId')
```

The workflow builds the tagged commit with `build.sh` on a macOS runner and with `build-linux.py` on a Linux
runner, then runs `paperlark/release.sh --tag <tag>` with the repository's token. It checks the checksums, that both
builds are of the tagged commit with no uncommitted changes, and that the commit extends `paperlark/chromium-<n>`
and the upstream commit in `UPSTREAM`. Then it creates the release with the assets and moves `main` to it. A failed
check fails the run, and nothing is published. To run a failed release again, use `gh run rerun <run> --failed`, or
`gh workflow run release.yml -R encodeous/pdfium --ref paperlark/chromium-<n> -f tag=<tag>` to run it with the
branch's current workflow.

To give a Mac without a GitHub login a new release while this repository is private, copy the zip into its
Paperlark download cache, `~/Library/Caches/paperlark/pdfium/<sha256>.zip`. Paperlark finds the new pin there
without downloading (it otherwise downloads with `gh release download`).

## Rolling

Roll to Chrome's stable branch every milestone (about every 4 weeks), and within a few days of a Chrome release
whose notes list a PDFium CVE. Never ship a branch Chrome has left.

- **Which branch.** PDFium branches with Chrome: `chromium/<n>` is Chrome's branch number for a milestone
  (https://chromiumdash.appspot.com/branches, or `git ls-remote https://pdfium.googlesource.com/pdfium
  'refs/heads/chromium/*'`).
- **Security fixes.** PDFium security bugs are filed in the Chromium tracker (issues.chromium.org, component
  Internals>Plugins>PDF), hidden until fixed. Fixes land on `main` and are merged to the branch of the current
  stable (and sometimes extended stable) milestone, so a branch gets them only while it is Chrome's stable branch.
  The public signal is the Chrome Releases blog (https://chromereleases.googleblog.com/, "Stable Channel Update for
  Desktop", CVEs listed "in PDFium"), with entries in NVD and OSV.

Steps, for branch `<n>` (here 8150):

```bash
git remote add upstream https://pdfium.googlesource.com/pdfium   # once
git fetch upstream main chromium/8150
git push origin upstream/main:refs/heads/upstream/main upstream/chromium/8150:refs/heads/chromium/8150
git switch -c paperlark/chromium-8150 paperlark/chromium-8127
git rebase --onto upstream/chromium/8150 $(sed -n 's/^COMMIT=//p' paperlark/UPSTREAM)
# Resolve the conflicts; drop a change that upstream made unnecessary. Keep two commits: PDFium, then the tooling.
# Update paperlark/UPSTREAM (BRANCH, COMMIT = upstream/chromium/8150's head, MILESTONE) and the "Current" lines above,
# and amend the paperlark/ commit with them.
git push origin paperlark/chromium-8150
```

Then on the build Mac: check out the new branch in `~/pdfium-build/pdfium`, `paperlark/build.sh all` (a roll needs a
fresh sync, about 2 minutes, and a clean build, about 4), `paperlark/build.sh unittests`, and Paperlark's checks with the
build (`PAPERLARK_PDFIUM_FROM=~/pdfium-build/dist`: `scripts/test.sh` with the test corpora, whose `CorpusTests`
compare PDFium's renders against its own expected PNGs, `scripts/build-app.sh` and `scripts/selftest.sh`). Then
push the release tag ("Releases"), and pin the new assets (tag, asset URL, SHA-256) in Paperlark's `inputs.toml`.

An upstream fix on the same branch: fetch `chromium/<n>`, push it, rebase `paperlark/chromium-<n>` onto it, update
`COMMIT`, force-push the branch (earlier release tags keep their commits), and push the tag `chromium-<n>-<build+1>`.

Each roll brings the branch's pinned Clang and `build/`: `use_lld=false` and the two iOS changes are the parts most
likely to need attention, and so are Xcode updates on the build Mac (new SDK stubs).

## Licences

PDFium is under the BSD 3-Clause licence (`LICENSE`, Copyright 2014 The PDFium Authors); our changes are under the
same licence. The binaries also contain third-party code from PDFium's DEPS, each under its own licence, shipped
with every release (`LICENSES.txt`, and `licenses/` in the zip and in each framework):

| Component | Licence | In the source |
| --- | --- | --- |
| PDFium | BSD 3-Clause | `LICENSE` |
| Abseil | Apache 2.0 | `third_party/abseil-cpp/LICENSE` |
| Anti-Grain Geometry 2.3 | AGG licence | `third_party/agg23/copying` |
| Dragonbox | Apache 2.0 with LLVM Exceptions, or Boost 1.0 | `third_party/dragonbox/src/LICENSE-*` |
| fast_float | MIT | `third_party/fast_float/src/LICENSE-MIT` |
| FreeType | FreeType Project License | `third_party/freetype/src/docs/FTL.TXT` |
| HarfBuzz | Old MIT | `third_party/harfbuzz/src/COPYING` |
| Highway | Apache 2.0, or BSD 3-Clause | `third_party/highway/src/LICENSE` |
| ICU | Unicode License V3 | `third_party/icu/LICENSE` |
| Little CMS | MIT | `third_party/lcms/src/LICENSE` |
| libjpeg-turbo | IJG and BSD 3-Clause | `third_party/libjpeg_turbo/LICENSE.md`, `README.ijg` |
| OpenJPEG | BSD 2-Clause | `third_party/libopenjpeg/src/LICENSE` |
| libyuv | BSD 3-Clause, with a patent grant | `third_party/libyuv/LICENSE`, `PATENTS` |
| LLVM libc++, libc++abi, libc | Apache 2.0 with LLVM Exceptions | `third_party/libc++/src/LICENSE.TXT`, `libc++abi/…`, `llvm-libc/…` |
| zlib | zlib licence | `third_party/zlib/LICENSE` |

That is what `gn desc out/<platform> //:pdfium deps --all` lists for this configuration (no XFA, V8, Skia or Rust,
so no libpng, libtiff or simdutf; Highway and libyuv since chromium/8127); check it on every roll and keep `LICENSES` in `build.sh` in step.

The scripts in `paperlark/` are under PDFium's BSD 3-Clause licence too.
