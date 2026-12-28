# Local patches (kancelot/crosspoint-reader)

Thin fork on upstream stable. Verified on **2.1.0** (main `67cd59b8`).
Do not track upstream develop; reapply once per stable release, starting
at the release candidate. Before each merge check whether upstream already
ships the feature (footnote preview card, Czech hyphenation) — if so, drop
that patch instead of reapplying it.

## PR #2 — footnote/X-Ray popup (`feat/footnote-popup`)

New files (no upstream conflict expected): `src/util/FootnotePreview.{h,cpp}`,
`src/activities/reader/FootnotePopupActivity.{h,cpp}`,
`test/footnote_preview/**` (incl. stubs `Epub.h`, `Print.h`, `Logging.h`, `HalMemory.h`),
`test/chapter_html_slim_parser/stubs/HalMemory.h`.

| File | Function / anchor | Purpose |
|---|---|---|
| `src/activities/reader/EpubReaderActivity.cpp` | includes `FootnotePopupActivity.h`, `util/FootnotePreview.h` | popup + extractor access |
| `src/activities/reader/EpubReaderActivity.cpp` | `popupHtml()`, `openFootnoteOrJump(href, tapped, framebufferHasPage)` before `openFootnoteSelect` | extract preview, open popup next to the link, `FootnoteResult` → `navigateToHref(href, true)`; fallback jump |
| `src/activities/reader/EpubReaderActivity.cpp` | `openFootnoteSelect()`: `linkFor` lambda, single-footnote and selector-result calls | popup instead of jump, anchored to the page link |
| `src/activities/reader/EpubReaderActivity.cpp` | `loop()` link tap: copy `PageLink` under `RenderLock`, call `openFootnoteOrJump` | tap on link opens popup. **Develop moved this block and calls `navigateToHref(tappedHref, true)` — change that call, or merge passes but tap still jumps** |
| `src/activities/reader/EpubReaderActivity.h` | `openFootnoteOrJump(...)` | declaration |
| `src/util/DictHtmlPages.cpp` | `buildDictionaryHtmlPages` heap checks use `HalMemory::getDefaultHeap()` | styled layout on PSRAM boards |
| `lib/I18n/translations/czech.yaml` | `STR_GO_TO_PASSAGE` | popup button (string exists upstream) |
| `test/CMakeLists.txt` | `add_subdirectory(footnote_preview)` | host tests |

Merge-time checks: popup hit boxes vs `wasScreenTapped` coordinate space under
UI scaling (2.1.0 has none; with it, the page snapshot needs
`GfxRenderer::PhysicalScope`); if upstream adds `Activity::wantsGrayFrame`
or reading guidelines, the popup background must honour them;
`Epub::readItemContentsToStream(..., allowEarlyStop)` signature unchanged;
stub names do not clash with common test stubs. `SECTION_FILE_VERSION` must
differ from every upstream value in use (PR #1 set 81; develop is higher).

## PR #1 — Czech hyphenation (`feat/czech-hyphenation-2.1.0`, separate branch)

Not part of the `feat/footnote-popup` branch; listed here so both patches
reapply together. Its hunks appear only after PR #1 merges.

| File | Anchor | Purpose |
|---|---|---|
| `lib/Epub/Epub/hyphenation/LanguageRegistry.cpp` | include `generated/hyph-cs.trie.h`, `czechHyphenator`, `EntryArray` 11→12, `{"czech", "cs", ...}` entry | register Czech patterns |
| `lib/Epub/Epub/hyphenation/Hyphenator.cpp` | `kIso639Mappings` add `{"ces","cs"}`, `{"cze","cs"}` | ISO 639-2 mapping |
| `lib/Epub/Epub/hyphenation/generated/hyph-cs.trie.h` | new generated file | Sojka patterns trie (regenerate via script, do not hand-edit) |
| `scripts/update_hyphenation.sh` | `process cs` | regeneration |
| `licenses/hyphenation.txt` | Czech patterns licence entry | attribution |
| `test/hyphenation_eval/HyphenationEvaluationTest.cpp` | `TEST(HyphenationEval, Czech)` | eval test |
| `test/hyphenation_eval/resources/czech_hyphenation_tests.txt` | new data file | eval corpus |

No `platformio.ini` change in either patch.

## After every merge, these must hold

```sh
grep -n "openFootnoteOrJump" src/activities/reader/EpubReaderActivity.cpp
# expect: definition + 3 call sites (single footnote, selector, loop link tap)
! grep -n "navigateToHref(tappedHref" src/activities/reader/EpubReaderActivity.cpp
grep -n "FootnotePopupActivity" src/activities/reader/EpubReaderActivity.cpp
grep -rn '"cs"' lib/Epub/Epub/hyphenation/LanguageRegistry.cpp
grep -n "add_subdirectory(footnote_preview)" test/CMakeLists.txt
```

Then: clang-format, full host tests (`ctest`), `pio run -e papermono`
(plus any other flashed target), device test list from PR #2.
