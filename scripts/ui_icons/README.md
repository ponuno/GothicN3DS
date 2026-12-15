# The bottom screen's button icons

The source pictures of the three buttons under the quick slots, from
[game-icons.net](https://game-icons.net):

| File | Icon | Author | Licence |
|---|---|---|---|
| `swap-bag.png` | [swap-bag](https://game-icons.net/1x1/lorc/swap-bag.html) | Lorc | [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/) |
| `book-cover.png` | [book-cover](https://game-icons.net/1x1/lorc/book-cover.html) | Lorc | [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/) |
| `breastplate.png` | [breastplate](https://game-icons.net/1x1/lorc/breastplate.html) | Lorc | [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/) |

`scripts/make_ui_icons.py` reduces them to 32x32 coverage and writes
`engine/ui_icons.h`. The panel tints that coverage itself, so the icons follow
the buttons' beige.

The icons are by Lorc (game-icons.net), CC BY 3.0. Keep this attribution in
the game's credits if the pictures stay in the build.
