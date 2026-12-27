# Local patches (kancelot/crosspoint-reader)

Thin fork on upstream stable. Verified on **2.1.0** (main `67cd59b8`).
Do not track upstream develop; reapply once per stable release, starting
at the release candidate. Before each merge check whether upstream already
ships the feature (footnote preview card, Czech hyphenation) — if so, drop
that patch instead of reapplying it.

## PR #2 — footnote/X-Ray popup (`feat/footnote-popup`)

New files (no upstream conflict expected): `src/util/FootnotePreview.{h,cpp}`,
`test/footnote_preview/**` (incl. stubs `Epub.h`, `Print.h`, `Logging.h`, `HalMemory.h`).

| File | Function / anchor | Purpose |
|---|---|---|
| `src/activities/reader/EpubReaderActivity.cpp` | includes `DictionaryDefinitionActivity.h`, `util/FootnotePreview.h` | card + extractor access |
| `src/activities/reader/EpubReaderActivity.cpp` | `openFootnoteOrJump(href)` before `openFootnoteSelect` | extract preview, open card, `FootnoteResult` → `navigateToHref(href, true)`; fallback jump |
| `src/activities/reader/EpubReaderActivity.cpp` | single-footnote action: `openFootnoteOrJump(currentPageFootnotes[0].href)` | card instead of jump |
| `src/activities/reader/EpubReaderActivity.cpp` | footnote selector result: `openFootnoteOrJump(footnoteResult.href)` | card instead of jump |
| `src/activities/reader/EpubReaderActivity.cpp` | `loop()` link tap: `openFootnoteOrJump(link->href)` | tap on link opens card. **Develop moved this block and calls `navigateToHref(tappedHref, true)` — change that call, or merge passes but tap still jumps** |
| `src/activities/reader/EpubReaderActivity.h` | `void openFootnoteOrJump(const std::string& href);` | declaration |
| `src/activities/reader/DictionaryDefinitionActivity.{h,cpp}` | ctor optional `footnoteHref`, members `footnoteHref`, `footnoteResultSent`, `lockNextConfirmRelease` (inherited Confirm release guard) | footnote mode of the card |
| `src/activities/reader/DictionaryDefinitionActivity.cpp` | `bodyArea()` bottom area adds button row when `footnoteHref` | reserve footer space |
| `src/activities/reader/DictionaryDefinitionActivity.cpp` | `footnoteButtonRect()`, `openFootnote()` | Go to Passage button geometry (metrics-based) + result |
| `src/activities/reader/DictionaryDefinitionActivity.cpp` | `loop()`: Confirm + button tap check **before** `detectTouchPageTurn` | button wins over page turn; `wasScreenTapped` non-consuming |
| `src/activities/reader/DictionaryDefinitionActivity.cpp` | `render()`: button draw, `STR_GO_TO_PASSAGE`, `STR_OPEN` hint | button UI |
| `test/CMakeLists.txt` | `add_subdirectory(footnote_preview)` | host tests |

Merge-time checks: button rect vs `wasScreenTapped` coordinate space under
UI scaling; tap-zone grid / pinch priority vs link tap; `STR_GO_TO_PASSAGE`,
`FootnoteResult`, `startActivityForResult`, `makeUniqueNoThrow` still exist;
`Epub::readItemContentsToStream(..., allowEarlyStop)` signature unchanged;
stub names do not clash with common test stubs.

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
grep -n "footnoteButtonRect\|detectTouchPageTurn" src/activities/reader/DictionaryDefinitionActivity.cpp
# expect: button tap check line number < detectTouchPageTurn line number in loop()
grep -rn '"cs"' lib/Epub/Epub/hyphenation/LanguageRegistry.cpp
grep -n "add_subdirectory(footnote_preview)" test/CMakeLists.txt
```

Then: clang-format, full host tests (`ctest`), `pio run -e papermono`
(plus any other flashed target), device test list from PR #2.
