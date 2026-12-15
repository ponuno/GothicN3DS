# The fonts the built-in interface font is made from (scripts/make_font.py)

- `GothicII-NK.ttf` — the Gothic 2 "Night of the Raven" interface face. It has
  the Latin letters, the full Polish set and the usual punctuation, but no
  Cyrillic, no German umlauts/`ß` and no arrows.
- `Alegreya-Medium.ttf`, `Alegreya-Bold.ttf` — Alegreya, by Juan Pablo del
  Peral / Huerta Tipografica, SIL Open Font License 1.1 (`OFL.txt`). The
  fallback for every character GothicII-NK.ttf does not have.

The generator picks a glyph from the Gothic face when that face's cmap has the
character, and from Alegreya otherwise; the two baselines are aligned by the
difference of their ascents. Thus English and Polish use the game's face while
Russian and German stay readable.
