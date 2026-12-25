# Languages

Utilities shows the language Q2 Pod is set to (System settings → Language), in 33 languages besides English. It has no
setting of its own, and it carries its own translations. A text or a language it lacks is in English.

- `<code>.tsv`: the translations, in Q2 Pod's own format: `# <name>`, then `key<TAB>English<TAB>translation`.
  A line's `%` conversions must be the English's; `%2$s` puts them in another order. A compiled text has 127 bytes
  at most (joined Arabic letters have three each): a file with a longer one is not used. A key such as `clip:Start` is
  an English word with more than one meaning: only what follows the colon is shown.
- `pack.json`: the font and the sizes to draw.
- `<code>.q2l`, `ascii.q2l`: compiled with the letters they need, for the tools' own pages.
- `<code>.menu.q2l`: the texts alone, for the pages Q2 Pod draws. Only the `.q2l` files go on the card.

To correct a translation, edit its `.tsv` and run `python3 tools/langpack.py build <code>` (needs Pillow with Raqm,
the fonts named in the script, and for Arabic arabic-reshaper and python-bidi). CI fails when a `.q2l` is out of date.

Letters are drawn from Liberation Sans, Noto Sans CJK (SIL Open Font License 1.1), Loma (TLWG, GPL with font exception)
and DejaVu Sans (Bitstream Vera licence). Common words are from the [q2-langs](https://github.com/lampsonlnguyen/q2-langs)
pack; units, currencies, places, months and weekdays are mostly from Unicode CLDR.
