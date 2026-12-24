# PDFium fork

This is a fork of [PDFium](https://pdfium.googlesource.com/pdfium/), Google's PDF library (the one in Chrome), with
prebuilt binaries for macOS, iOS, Linux (x64 and arm64) and WebAssembly. It is PDFium's own repository, with its
full history, plus a few changes as ordinary commits, and the scripts that build and publish the binaries. The
changes are not sent upstream.

## Branches

| Branch | What |
| --- | --- |
| `fork/chromium-<n>` | Upstream `chromium/<n>` with no change, then one commit for each change to PDFium, then one commit with the release tooling (this `fork/` directory and `.github/workflows/release.yml`). There is no merge. So `git log <upstream>..fork/chromium-<n>` is the list of our changes. A release can add commits on top. The next roll moves each of them into the commit of the change that it corrects. Each release builds from it. |
| `main` | The latest release: its tree, with this README as the top-level `README.md` (upstream's README is on the other branches). |

Current: **`fork/chromium-8154`**, on upstream `chromium/8154` (Chrome 159, the branch Chrome 159.0.8154.113
stable ships) at [`0e1e2a6f7b72`](https://pdfium.googlesource.com/pdfium/+/0e1e2a6f7b72d979f6771d922c61c3c52323632a)
(2026-12-03), with M159's merged limits on the points and contours of a glyph outline.
`fork/UPSTREAM` pins the branch and commit.

The changes, in the order of the commits on top of upstream. Each change is one commit, and its message gives the
details. Change 14 has one commit for each upstream fix.

1. **Build libpdfium as a shared library that exports the public API.** `pdfium` is a component, so a release build
   makes it a static library with hidden symbols. pdfium-binaries carries the same change.
2. **Read /ToUnicode bfranges that cross a 256-code boundary.** Core Graphics writes them for large CJK subset fonts;
   upstream drops the whole `beginbfrange` block, so the text comes out as raw codes. With a unit test,
   `CPDFToUnicodeMapTest.BFRangeCrossing256Codes`.
3. **Let gn gen for iOS run without `ios_automatically_manage_certs`**, which Chromium's `build/` no longer declares.
4. **Build the Apple platform on iOS too**, for its system fonts (upstream wires it only for macOS).
5. **Reuse a full-size image decode whatever the bitmap's size.** Upstream decodes an image again on every render
   into a bitmap larger than the image (high-resolution tiles); 1.41× faster transparency tiles, same
   pixels. With a unit test, `CPDFPageImageCacheTest.FullSizeDecodeIsReusedForLargerBitmaps`.
6. **Count the glyphs of a text object**: `FPDFTextObj_CountCharCodes` gives one character code for each glyph
   that the object shows. With the embedder test `FPDFEditEmbedderTest.TextObjectCharCodes`.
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
   document can't draw those fonts. Text extraction of a 1,360-page book runs 25 % faster with it; the words are the
   same (where a line breaks, or the order of an equation's subscripts, may differ). With the embedder test
   `FPDFTextEmbedderTest.TextOnlyFonts` and `text_only_fonts.in`.
9. **Build a complete static library too.** `pdfium_static` archives the objects of the shared library and of
   Chromium's libc++ and libc++abi into `obj/libpdfium.a`, in the same `ninja` run from the same objects, so a program
   links PDFium with no shared library and no other C++ runtime. `pdfium` and `pdfium_static` share their deps
   (`pdfium_library_deps`).
10. **Meter the work of PDFium** (`FPDF_SetDefaultWorkLimits`, `FPDF_SetPageWorkLimits`, `FPDF_GetDocumentWork`,
   `FPDFPage_GetWorkLimitExceeded`, experimental). The principle: a meter (`fxcrt::WorkMeter`) is always current
   while PDFium runs. It is the process default for work outside a page (the open, the page tree, the outline,
   the sizes), the document's for what the document keeps (parsed objects, object streams, font programs, colour
   profiles), the page's for its load, each render's, and a meter of its own for each API call that parses or draws
   alone (`FPDFText_LoadPage`, `FPDFImageObj_GetBitmap`, `FPDFPageObj_GetRenderedFillPattern`). Every allocation or loop that grows with
   the input passes a count: objects any holder appends (again at each form draw, each tiling cell and Type 3
   character a render draws again), saved states, nested marks, the elements of each array and dictionary the
   parsers make; points, character codes, dash entries and the dashes that AGG draws; stream bytes after filters (flate, LZW and run-length stop
   before they pass the limit); the decoded bytes of each image at the size in its data (JBIG2 images and their growth,
   glyph bitmaps, inline images, and JPX at OpenJPEG's 4 bytes a sample of each component after its palette and its
   conversion of YCbCr); the pixels of tiling cells, function and mesh
   shadings, and PostScript operators run; and the paths clip states copy. The default and a document check each
   count alone and never stop, and what they count inside a page's scope adds up on the page's meter; a page, a render and a call add up, and past a limit the parse or the render stops at
   the next object. A stop never leaves a part of a result in a cache that outlives its scope: a cut Type 3 glyph,
   glyph bitmap or appearance is not kept, a cut mask fails its image, and the document's own loads run under the
   document's meter, so a page's stop never empties them. PDFium makes no squiggly appearance whose steps add nothing. The page image cache
   keeps no image too large to realize after a trim. With no limit set, PDFium counts nothing and works as
   upstream, with two exceptions. The squiggly loop no longer hangs. The AGG dashes always end, where upstream fails a
   check or never ends. Where the reduction of the phase in single precision falls below 0 or far past the cycle, an
   exact `fmod()` takes its place. A segment whose dashes are each at most half the spacing of floats near its length
   ends the stroke. The cycle that turns dashes off counts only the 32 entries that AGG keeps, and a cycle that is not
   a number strokes solid. The dashes count on the render alone, and not on the tally of the page, because each tile
   draws them again. Under a meter that checks each count alone, they never stop. A JPX decode fails when what
   OpenJPEG allocates for it, freed or not, does not fit in the image bytes that remain on the meter
   (`third_party/libopenjpeg/opj_malloc.cc`): its headers, its code-blocks, its palette and its colour conversion.
   A realloc counts only its growth, through a size header on each block, because OpenJPEG grows the buffer of a tile
   at each of its tile-parts. An image whose conversion of YCbCr does not fit fails, and never draws its YCbCr samples
   as RGB.
   Only what the decode keeps counts, so a page of many small images does not count the buffers of each decode.
   `FPDF_PAGE_WORK_DASHES` (7) stays reserved, and no call reports it. With the embedder tests
   `FPDFViewEmbedderTest.PageWorkLimits`, `PageWorkLimitsLeaveNoPartOfAResult` and `PageWorkLimitsCountJpxDecode`
   (`page_work_limits.in`, `page_work_reuse.in`, `jpx_decode_bytes.in`, `jpx_tile_parts.in`,
   `jpx_sycc444.in`).
11. **Map Type 1 glyph names and draw text through FreeType on Apple too.** Upstream makes a Core Graphics font for
   each Type 1 font on Apple, and maps its glyph names with it. Text drawn with `FPDF_RENDER_NO_NATIVETEXT` never uses
   that font, and `CPDF_Type1Font::LoadGlyphMap` now maps the names through FreeType as on the other platforms;
   Apple then picks fallback fonts as Linux does, except for the lowercase codes of an all-caps Type 1 font: there
   Apple picks by the glyph that the name map gave (`ext_gid_`), and Linux by the capital that replaces it. On an
   M4, a 300-page file with its own Type 1 font dictionaries on each page loads its pages and their text 27-32 %
   faster (1,800 Core Graphics fonts not made), and a 214-page pdfTeX paper 13-18 % faster.
   With AGG, text draws with the glyphs of FreeType on Apple, whatever the flags of a draw:
   `CFX_AggDeviceDriver::DrawDeviceText()` draws nothing, as on the other platforms. Core Graphics made the platform
   font of a font on its first draw with no lock, and the documents and threads share the fonts of the font manager.
   The bitmaps that a render makes for a transparency group, a soft mask, a tiling pattern or a Type 3 glyph are
   devices of their own, so no flag of one draw reached them all. Skia without `FPDF_NO_NATIVETEXT` draws text of its
   own, with a typeface that it makes under the lock of the face.
   The Core Graphics code of the renderer is gone: no AGG device makes a `CGBitmapContext`, and a font has no
   platform font. In the build of the release (no V8 or XFA), AGG on a Mac matches the expectations of the other
   platforms. The Mac expectations of the XFA tests stay, and no run has checked them since.
12. **Let several threads share one document.** The reference counts of objects and strings are atomic, and so are
   the lock counts of dictionaries and arrays, which each const iteration changes. The globals that hold the state of
   one call are thread-local: the last error, the depth of the syntax parser and of Type 3 char loads, the flags of a
   callback to the embedder. Each thread has its own current work meter, and a call can be cancelled from any thread:
   its next count fails, also for what the document loads for it.
   A face of FreeType has a lock, which each call that uses its state holds, and a caller holds across a sequence
   such as a charmap choice and its lookups. A read of the flags of a face holds it too, because the design of a
   multiple master face writes them. The library has a lock for the make and the free of a face. The font
   mapper and the font globals lock their caches, and a cache that keeps a raw pointer takes a reference only from a
   count above 0.
   A PDF font fills its tables on first use under a lock of its own, or publishes its /ToUnicode map with a
   compare-and-swap. A map or a Type 3 char that a stop cut is not kept.
   The glyph cache of a face has a lock. A miss renders its glyph with no lock of the cache, and the first insert
   wins. Each thread remembers the glyphs that it found, so that a find of one again takes no lock. The font
   manager finds a glyph cache under a lock, and takes a reference only from a count above 0.
   Threads read the objects of a document at once, and one thread at a time parses or adds one: the object map has a
   lock, and a recursive parse lock holds a parse from its miss to its publication. An object or an object stream
   that a cancel cut is not kept. The string pool of a document locks its insert. A dictionary that
   `FPDF_ImportPages()` copies keeps the string pool of its source document, so the two documents then share one pool.
   One mutex covers the resource caches of a document for a find, an insert or an erase. A build runs outside it,
   and the first insert wins. A purged font dies after the unlock.
   The shared lazy state of patterns, PostScript functions, Type 3 glyph caches, transfer functions and JBIG2
   symbol dictionaries is set in a constructor or under a lock. A PostScript function runs each call on a stack of
   its own. A shading that fails its check stays not loaded, so a second use of it fails too, as the first does.
   A Type 3 font with no `/Resources` loads a glyph with the resources of the content that the thread parses or
   draws (`CPDF_Type3Font::ScopedContentResources`), not with those of the content that named the font last on any
   thread. The PDF specification names the resources of the page, and upstream used those of the content that named
   the font. This rule keeps a font that a form names, whose glyphs need the resources of the form, and is the same
   on each thread. A glyph width of a substitute font puts back the design of the multiple master face that it varies.
   The map of the timers of the forms has a lock, and each live timer of the process has its own ID.
   lcms2 reads the time with `gmtime_r()` (`HAVE_GMTIME_R` in `third_party/BUILD.gn`), and `cmsD50_xyY()` returns a
   constant (`third_party/lcms/src/src/cmswtpnt.c`), so threads share it with no race.
   A render with a work (`FPDF_RenderPageBitmapWithWork()`) keeps its state and its meter in the call, not in the
   page, so threads render one page at once, and any thread can cancel the work (`FPDFWork_Cancel()`). A render
   writes nothing to a page object. The draws with a work of one page count on one tally of the page, so the draws
   in flight stay within the limits of one draw. A kept decode stays on the tally while a draw uses it. `public/fpdf_threads.h` and `fpdfsdk/fpdf_threads.cpp` hold the calls with a work,
   and the header gives the lock that an embedder holds for each call.
   The decoded images of a page are shared: one draw decodes an image, and the draws on other threads wait for it,
   or decode alone when their render stops or pauses. An image draw decodes into its own loader, not into the
   image. The cache keeps the decode of one draw context for each image, and a draw in another context decodes
   alone. A huge decode stays only while a draw uses it, so the draws in flight share one copy.
   `FPDF_LoadPageWithWork()` loads a page that a walk of the page tree found before, with a work, and writes
   nothing. A cancel of the load leaves no page error. The walk stays in the calls under the exclusive lock, and reads the tree only as far as the page.
   `FPDFText_LoadUnrotatedPage()` loads the text of a page as if it had no `/Rotate`, with a work, and writes
   nothing.
   `FPDFPage_PrepareAnnots()` builds the annotation list of a page, with its appearances, under the exclusive lock
   and one budget. A list draws an annotation that `/Annots` names more than once only once.
   A render with a work and `FPDF_ANNOT` draws that list and writes nothing. `FPDF_FFLDrawWithWork()` draws the
   form fields with a work. It finds the page view and never makes one, and the draws of one view take turns.
   `FORM_OnAfterLoadPage()` parses the appearances of the fields under one budget. Only it and the prepare keep the
   appearances that they parse. A draw of the fields, with a work or not, frees what it parses at its end.
   A cancel also stops a draw inside its long loops. These are the path and the sweep of AGG, each segment of dashes,
   the rows of a function shading and the triangles of a mesh. They are also the rows of a stretch and the copy of a
   large decode.
   `fpdf_threads_embeddertest.cpp` renders the tiles of each page of `threads.pdf` on 8 threads, with cancels at
   random checks, and compares them with the tiles of one thread. It also cancels a load and a render at each check,
   and compares the next render with the render of a document that no cancel cut. A third test renders two documents
   of one file while the pages of one of them close and load again, and then that document closes. A fourth test opens
   a document of one file on each thread with no font info, so that the documents share a multiple master face.
   A fifth test reads the objects, the fonts, the images of each filter, the links and the outline of one document
   on 8 threads, with no font info, and compares them with the reads of one thread (`threads_reads.in`). Each
   round of the threads reads a document that no thread read before, so the threads fill its lazy state at once,
   except the link lists and the top-level outline items, which the reads of the destinations fill first.
13. **Decode a JPX image whose channels and colour space disagree with no `CHECK`.** Upstream's
   `CJPX_Decoder::Decode()` fails a `CHECK` in two cases. In the first, the image has fewer channels than its colour
   space has components. The colour space of the PDF can have more, such as `/DeviceCMYK` over three channels, or a
   JP2 colour box can say CMYK over three channels. `Decode()` now returns false, and the image fails as an image
   that does not decode. In the second, the image has more components than the bitmap of its decode has bytes, such
   as six components of one pixel under `/DeviceGray`. The decode now points only at the channels that it writes, and
   the image draws. With the embedder tests `FPDFViewEmbedderTest.JpxImageWithTooFewChannels`
   (`jpx_fewer_channels.in`) and `JpxImageWithMoreComponentsThanPixelBytes` (`jpx_many_components.in`).
14. **Upstream fixes from PDFium's `main`**, which `chromium/8154` does not have. Each one is a commit that names its
   upstream commit, so the next roll drops it when the new branch has it:
   - `60085d8ad65d` checks the range of the text matrix that `CFX_Face::RenderGlyph()` gives FreeType. A huge matrix gave
     a signed overflow in FreeType.
   - `7621defffc17` refuses a JPEG 2000 image wider or taller than 64M - 1 samples, because the inverse DWT of OpenJPEG
     computes its indices in 32 bits. The fork adds the unit test `fxcodec.CreateRefusesImageOf64MColumns`.
   - `3d0fa6231b46` remembers that the start of a JPEG decode failed. Without it, a progressive JPEG with an error in a
     late scan decodes all its scans again for each row.
   - `59e360391152` and `fb13be4abf30` decode a JPEG 2000 image with `/ImageMask true` as a mask of 1 bit, and refuse one
     that is not. Such an image read past an empty list and ended the process.
   - `2be387ab2df4` makes a colour that is not a number black. It gave an index outside a table.
15. **Read each expression of the optional content one time.** A `/VE` array can name one array many times, also itself.
   Upstream read it again at each name, up to 32 levels deep, so a file of 1 kB could take years and no cancel ended it.
   Now `CPDF_OCContext` keeps the value of each expression array and of each membership dictionary, as it keeps the
   state of each layer. An array that names itself reads as false there. Upstream also searched the lists of the
   configuration again for each layer, so a file of 100,000 layers took minutes. Now one pass over the lists gives each
   layer its state. An `/Intent` array that many layers or configurations name is also read one time. With the embedder
   tests `FPDFViewEmbedderTest.OptionalContentReadsEachExpressionOnce`, `OptionalContentReadsEachIntentOnce` and
   `OptionalContentStates`.
16. **Hide an annotation whose `/OC` is off.** Upstream reads the optional content of the page content only, so an
   annotation or a form field on a hidden layer draws. Now each render and each draw of the form fields leaves it out,
   and `FPDFPage_Flatten` does not make it part of the page. With the embedder test
   `FPDFFlattenEmbedderTest.OptionalContentOfAnnotations` (`annotation_optional_content.in`).
   An annotation follows the rules that upstream has for the page content. So a `/ViewState` in the `/Usage` of a layer
   counts also with no `/AS`, and a configuration of `/Configs` for the view counts before `/D`. An `/OCGs` array that
   many membership dictionaries name is read one time, and a stop ends the draw of the form fields. With the embedder
   test `FPDFViewEmbedderTest.OptionalContentReadsEachListOnce`.
17. **Tell where each object is read from** (`FPDF_GetObjectPlaces` and `FPDF_GetFileTable`, experimental). They give the
   place in the file of each object, or its object stream and index, the catalog, and whether the document rebuilt the
   file. So an embedder with a parser of its own can tell that both read the same objects of a damaged file. With the
   embedder tests `FPDFViewEmbedderTest.GetObjectPlaces` and `GetFileTableTellsALateRebuild`.
18. **Read the default `/Decode` of an image from the `/Range` of its Lab ICC profile.** Upstream takes 0 to 1 for each
   ICC profile, but its transform of a Lab profile takes L\*, a\* and b\*. So an image of 16 or 4 bits with no `/Decode`,
   or with a palette in such a profile, was black. An image of 8 bits keeps its path and its colours. A Lab profile
   with no `/Range` breaks the rule of PDF, and its images of 16 or 4 bits stay black. With the unit test
   `CPDFDIBTest.LabProfileDefaultDecodeIsItsRange` (`lab_profile.icc`).

## Building

On a Mac with Xcode and about 5 GB of free disk:

```bash
mkdir pdfium-build && cd pdfium-build
git clone -b fork/chromium-8154 https://github.com/encodeous/pdfium.git pdfium   # the directory must be "pdfium"
PDFIUM_BUILD_HERE=1 pdfium/fork/build.sh all
```

`build.sh sync` clones depot_tools, writes `.gclient` and runs `gclient sync` for PDFium's DEPS (third-party code
and the toolchain, all from Google, pinned by DEPS); it never touches the checkout itself. `build.sh build` compiles
the checked-out tree for `mac-arm64`, `mac-x64`, `ios-device-arm64` and `ios-simulator-arm64` and packages
`dist/PDFium.xcframework.zip` (with `PDFium.xcframework`, `licenses/` and `BUILD_INFO`),
`dist/PDFium-static.xcframework.zip` (the same with `PDFium-static.xcframework`), their `.sha256`, `LICENSES.txt` and
`BUILD_INFO`. `build.sh unittests [<gtest filter>]` builds and runs PDFium's `pdfium_unittests`
for mac-arm64. On a Mac mini M4 the first sync takes about 2 minutes and a clean build about 4; a change to one
file rebuilds in seconds. The script refuses to run unless `PDFIUM_BUILD_HERE=1`.

gn args (all platforms): `is_debug=false is_component_build=false pdf_is_standalone=true pdf_enable_v8=false
pdf_enable_xfa=false pdf_enable_brotli=false pdf_use_partition_alloc=false clang_use_chrome_plugins=false
treat_warnings_as_errors=false symbol_level=0 use_lld=false`, so AGG rendering and no V8, XFA or Skia, as
pdfium-binaries builds it. Plus
`mac_deployment_target="13.0"`, or for iOS `ios_deployment_target="17.0"`,
`target_environment="device"|"simulator"`, `ios_enable_code_signing=false` and `use_blink=true` (libjpeg_turbo's
BUILD.gn asserts it on iOS; nothing from Blink is built). `pdf_enable_brotli=false` leaves out the experimental
Brotli filter, which upstream builds since chromium/8154. A program must also turn it on, and the work meter does not
count what it makes. `use_lld=false` uses Xcode's linker: the branch's lld
can't read the macOS/iOS 27 SDK stubs.

The frameworks are signed ad hoc; an app signs its embedded copy with its own identity.

**Linux** (since `chromium-8078-2`, 2026-10-30): `fork/build-linux.py all` builds the same checkout for Linux x64 on
a Linux machine, in a gclient root of its own (a root's `.gclient` names one target OS), with the gn args above less the Apple ones (`target_os="linux" target_cpu="x64"`, PDFium's own Clang,
lld and Debian sysroot), and packages `dist/pdfium-linux-x64.tgz` (`lib/libpdfium.so`, `include/`, `licenses/`,
`BUILD_INFO`: pdfium-binaries' layout) and `dist/pdfium-linux-x64-static.tgz` (the same with `lib/libpdfium.a`), each
with its `.sha256`, and `BUILD_INFO.linux`. It cross-compiles the same for Linux arm64 (`target_cpu="arm64"`, with
Chromium's Debian arm64 sysroot, which `sync` gets through `target_cpu = ["arm64"]` in `.gclient`) into
`dist/pdfium-linux-arm64.tgz` and `dist/pdfium-linux-arm64-static.tgz`, as pdfium-binaries does.
`build-linux.py unittests` runs `pdfium_unittests` for x64.

### WebAssembly

`fork/build-linux.py build` also builds `pdfium_static` for `wasm32-wasip1`, into `dist/pdfium-wasm32.tgz`
(`lib/libpdfium.a`, `include/`, `licenses/`, `BUILD_INFO`). The compiler is the clang of wasi-sdk 34, which `sync`
downloads into `wasi-sdk/` in the gclient root (the archive's SHA-256 is in the script). The build needs no change to
PDFium or to Chromium's `build/`:

- `gn gen out/wasm32` with the Linux args and `use_custom_libcxx=false custom_toolchain="//fork/wasm:wasm32"`. gn
  configures the build as for Linux x64.
- The tools of the toolchain (`fork/wasm/clang`, `clang++`, `llvm-ar`, ...) are links to `fork/wasm/clang.py`. It
  drops the flags of the x64 target, its sysroot and the x86 SIMD of zlib and libjpeg-turbo. It compiles each x86-only
  object empty, adds `--target=wasm32-wasip1`, the sysroot of wasi-sdk and `-mllvm -wasm-enable-sjlj
  -mexception-handling`, the wasm exceptions that libjpeg-turbo's `setjmp` needs. The archive keeps only wasm objects,
  so nasm's x86 objects stay out.

The locks of the multi-threaded changes need no flag. The wasip1 libc++ of wasi-sdk builds `std::mutex` and
`std::shared_mutex` over the pthread stubs of wasi-libc, which never block in one thread. The library holds no C or
C++ runtime. Link it with wasi-sdk's `libc++`, `libc++abi`, `libc`, `libsetjmp`, `libwasi-emulated-mman` and
`libwasi-emulated-getpid`, for `wasm32-wasip1` with `-mllvm -wasm-enable-sjlj -mexception-handling`. A host
supplies the WASI imports. A document then draws as on Linux, except fonts that the file does not embed: no
system fonts exist, so PDFium uses its own standard fonts.

### Static libraries

Each build also archives `pdfium_static` (change 9): one `libpdfium.a` per platform that holds all of PDFium, its
third-party code and Chromium's libc++ and libc++abi (in the `std::__Cr` namespace, so it cannot clash with the C++
runtime of the system or of Swift). Its `FPDF*` functions are the API of the shared library, with the same headers.

- **Apple:** `PDFium-static.xcframework` has one library each for macOS (arm64 + x86_64), iOS (arm64) and the iOS
  Simulator (arm64), with the public headers. Link the slice of the target, `-lpdfium` (or add the xcframework to
  the target in Xcode). PDFium calls no system framework: in the archive, only Abseil's time zone lookup imports
  CoreFoundation, and nothing of PDFium uses it. No `PDFium.framework` is embedded, signed or loaded, and no
  `install_name_tool` step is needed. A Rust staticlib that links it (`cargo:rustc-link-lib=static=pdfium`) carries PDFium inside, so the app
  links that one archive.
- **Linux:** `lib/libpdfium.a` of `pdfium-linux-x64-static.tgz` or `pdfium-linux-arm64-static.tgz`. Link
  `-lpdfium`, `-lm -lpthread` and `-lgcc_s` (the unwinder); a Rust program links these already. Nothing else is needed at run time but glibc.

## Releases

Releases are named **`chromium-<n>-<build>`**: the upstream branch number and the build number on it, from 1
(`chromium-8154-1`, `chromium-8154-2` after a change to the fork or an upstream fix on the same branch,
`chromium-8195-1` after a roll). The tag points at the commit on `fork/chromium-<n>` the release was built from.
Assets: `PDFium.xcframework.zip`, `PDFium-static.xcframework.zip`, their `.sha256`, `LICENSES.txt` and `BUILD_INFO`
(commit, upstream, the fork's changes, toolchain, gn args), and `pdfium-linux-x64.tgz`, `pdfium-linux-x64-static.tgz`,
`pdfium-linux-arm64.tgz`, `pdfium-linux-arm64-static.tgz` and `pdfium-wasm32.tgz` with their `.sha256`, built from
the same commit.

Before a release, the tests pass on a Mac too. In the gclient root of `build.sh`, make an out folder with the
mac-arm64 gn args, `symbol_level=1` and `dcheck_always_on=true`, and build `pdfium_unittests pdfium_embeddertests
pdfium_test pdfium_diff`. From `pdfium/`, run `pdfium_unittests`, `pdfium_embeddertests --use-renderer=agg` (also
with `--work-limits`) and `vpython3 testing/tools/run_pixel_tests.py --build-dir <out> --use-renderer=agg`, with
depot_tools on the `PATH`. Each test passes.

A release is built and published in CI: push its tag, an annotated tag on the commit of `fork/chromium-<n>`
to release, and `.github/workflows/release.yml` does the rest. Push the branch first, so the tag extends it:

```bash
git push origin fork/chromium-8154
git tag -a chromium-8154-1 fork/chromium-8154 -m "PDFium chromium-8154-1 (chromium/8154 at 0e1e2a6f7b72, build 1)"
git push origin chromium-8154-1
gh run watch -R encodeous/pdfium $(gh run list -R encodeous/pdfium -w release -L 1 --json databaseId -q '.[0].databaseId')
```

The workflow builds the tagged commit with `build.sh` on a macOS runner and with `build-linux.py` on a Linux
runner, then runs `fork/release.sh --tag <tag>` with the repository's token. It checks the checksums, that both
builds are of the tagged commit with no uncommitted changes, and that the commit extends `fork/chromium-<n>`
and the upstream commit in `UPSTREAM`. Then it creates the release with the assets and moves `main` to it. A failed
check fails the run, and nothing is published. To run a failed release again, use `gh run rerun <run> --failed`, or
`gh workflow run release.yml -R encodeous/pdfium --ref fork/chromium-<n> -f tag=<tag>` to run it with the
branch's current workflow.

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

A roll rebases each commit and never squashes, so the history shows what changed in each change. These are the rules:

- One change is one commit, in the order of the list above. The tooling is the last commit. A later fix goes into the
  commit of the change that it corrects.
- An adaptation to new upstream code goes into the commit of the change that needs it. One line of its message says so,
  for example "For chromium/8154: ...". No commit only solves conflicts.
- When upstream has a change of ours, drop its commit, and remove it from the list above.
- `git range-diff` compares the old commits with the new ones. Read it before the push: each difference has a cause.

Steps, for branch `<n>` (here 8195, from 8154):

```bash
git remote add upstream https://pdfium.googlesource.com/pdfium   # once
git fetch upstream chromium/8195
old=$(sed -n 's/^COMMIT=//p' fork/UPSTREAM)
git switch -c fork/chromium-8195 fork/chromium-8154
# Move each fix that a release added on top into the commit of its change.
git rebase -i $old
git tag before-roll
git rebase --onto upstream/chromium/8195 $old
# Resolve each conflict in the commit that has it.
# Update fork/UPSTREAM (BRANCH, COMMIT = upstream/chromium/8195's head, MILESTONE) and the "Current" lines above,
# and amend the tooling commit with them.
git range-diff $old..before-roll upstream/chromium/8195..fork/chromium-8195
git push origin fork/chromium-8195
```

A conflict shows only the lines that both sides changed. So read the upstream commits too. A new cache, a new global or
a new loop over the input needs the locks and the meter of changes 10 and 12.

Then on a Mac: check out the new branch, `fork/build.sh all` (a roll needs a fresh sync, about 2 minutes, and a
clean build, about 4), `fork/build.sh unittests`, the Mac tests of "Releases", and the tests of the programs that
link the build. Then push the release tag ("Releases").

An upstream fix on the same branch: fetch `chromium/<n>`, rebase `fork/chromium-<n>` onto it, update
`COMMIT`, force-push the branch (earlier release tags keep their commits), and push the tag `chromium-<n>-<build+1>`.

Each roll brings the branch's pinned Clang and `build/`: `use_lld=false` and the two iOS changes are the parts most
likely to need attention, and so are Xcode updates (new SDK stubs).

## Licences

PDFium is under the BSD 3-Clause licence (`LICENSE`, Copyright 2014 The PDFium Authors); the fork's changes are under the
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

That is what `gn desc out/<platform> //:pdfium deps --all` lists for this configuration (no XFA, V8, Skia, Rust or
Brotli, so no libpng, libtiff or simdutf; Highway and libyuv since chromium/8127); check it on every roll and keep `LICENSES` in `build.sh` in step.

The scripts in `fork/` are under PDFium's BSD 3-Clause licence too.
