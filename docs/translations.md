# Translations

The menu's texts use gettext catalogues. English is the key: a text in the source code is its English wording, and a
catalogue maps it to another language. A text with no translation, or one whose translation is refused, shows in
English.

## Files

| File | Contents |
| --- | --- |
| `lang/menu.pot` | The template: every text marked in `src/`, generated |
| `lang/es.po` | Spanish (Latin America) |
| `lang/pt.po` | Portuguese (Brazil) |
| `lang/zh.po` | Chinese (Simplified) |

The image carries each catalogue as a GNU MO file, made by `scripts/make_frontend.py`; `make lang` writes the same
files to `out/lang/` for the host tests. The menu reads a catalogue when its language is first chosen, in Settings >
General > Time & language > Language or the language list of the first start (`src/core/lang.h`).

## Marking a text

Every text drawn on screen goes through a marker from `src/core/lang.h`:

| Marker | Use |
| --- | --- |
| `T("text")` | The text in the language in force |
| `N_("text")` | Marks a text in a table for the catalogue; the drawing code calls `T()` on it |
| `TN("one", "other", n)` | The plural form for `n` |
| `TC("context", "text")` | The same English text with another meaning, told apart by the context |
| `NC_("context", "text")` | `TC()`'s marker for a table entry |

A marker takes string literals only. A translation keeps the English text's printf conversions, in the same order or
numbered (`%1$s`); a translation whose conversions differ is not used.

## Adding or changing a text

1. Write the English text in the source with a marker.
2. Regenerate the template:

   ```sh
   python3 -I scripts/lang_pot.py
   ```

3. Add the entry to every `lang/<code>.po` with its translation. Every entry of the template must be translated in
   every catalogue: none empty, none marked fuzzy, none missing.
4. Check the catalogues against the template:

   ```sh
   python3 -I scripts/lang_pot.py --check
   python3 -I scripts/lang_mo.py --check
   ```

The fast tier runs both checks. A change to what a screen draws also updates the layout references
([testing.md](testing.md#layout-references)).

A change to the Chinese catalogue can change files whose SHA-256 is pinned: the menu's Chinese glyph file
(`scripts/build_cjk.py`, pins in `fonts/cjk-sc.json`), which holds every character the catalogue uses, and the built-in
themes (`scripts/build_theme.py`, pins in `themes/<id>.json`), whose packs hold the home screen's Chinese texts. The
fast tier's build-theme step reports a difference. Once the change is confirmed, write the new pins with
`python3 -I scripts/build_cjk.py --update` or `python3 -I scripts/build_theme.py --update`.

## Checks

| Command | Checks |
| --- | --- |
| `python3 -I scripts/lang_mo.py --check` | Every catalogue against the template: complete, the same printf conversions, the language's number of plural forms and its `Plural-Forms` header |
| `python3 -I tests/layout_tour.py --untranslated all` | Every scene of the layout tour in a stand-in language whose texts are the English with each letter's case swapped; fails on any line still drawn in English, which means a text the catalogue does not reach |
| `python3 -I tests/layout_tour.py --untranslated all --lang zh` | The same with the Chinese catalogue |
| `python3 -I scripts/lang_review.py OUT_DIR` | Writes `OUT_DIR/<code>.tsv` for a reviewer: English, translation, where the text shows and the most columns it may take, from the host builds in `out/host/` and `out/host-h700/` |

The full tier runs the untranslated checks through `tests/run_untranslated.py`, which skips a check whose inputs have
not changed since it last passed. Product and service names (PaperPlane, Wi-Fi, Bluetooth, RetroArch and others),
button names and system names stay in English and are not reported (`KEEP_ENGLISH` in `tests/layout_tour.py`).

## Adding a language

1. Add the language to `enum pp_lang` in `src/core/lang.h`, and its code, its name in its own language and its plural
   rule to `pp_langs` and `plural_index()` in `src/core/lang.c`.
2. Add its `Plural-Forms` rule to `LANGS` in `scripts/lang_mo.py` and its plural function to `strings_text()` in
   `scripts/build_theme.py`.
3. Create `lang/<code>.po` with the header the other catalogues have (`Language`, `Content-Type` and `Plural-Forms`)
   and a translation for every entry of `lang/menu.pot`.
4. Add the code to the `--lang` choices of `tests/layout_tour.py`.

The menu's fonts draw code points 32 to 255 and, through the Chinese glyph file, Simplified Chinese; any other
character is drawn as `?`. A language that needs other characters needs font support first. The scraper requests
texts in Spanish, Portuguese or Chinese and otherwise English (`src/scrape/pp_scrape.c`).

## Wording

- Keep texts short and conventional, as on a game console or phone: a label, a value or a brief message, with no
  explanations on screen.
- Use one term for one thing throughout a language, and the terms the English uses for screens and settings.
- Translate the meaning, not the words.
- Fit the room: `scripts/lang_review.py` gives the most columns a text may take, and the layout references show where
  a translation is cut or drawn in a smaller font.
- Keep product, service, system and button names as they are.
