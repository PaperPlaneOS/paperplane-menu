Starter, a PaperPlane theme to start from

A small theme with every line of theme.txt explained: a row of system icons on the systems page, game lists with
box art, a background picture for every screen and two systems with their own, and moved text.

Make it yours
- Copy this folder and give the copy a new name: a-z, 0-9 and "-", at most 32 characters. The name is the
  theme's id.
- In theme.txt, change theme.name, theme.author and theme.licence first.
- Replace the pictures in art/ with your own, or change the colours in make_art.py and run it again:
  python3 make_art.py
- THEME-SPEC.md describes the format and every key in one file. Give it to an AI assistant with your pictures
  and a description of the theme you want.

Preview it on a computer
With the theme kit: python3 tools/theme_preview.py path/to/your-theme
It shows the main screens at every screen size and lists anything the converter warns about or refuses.

Install it
Copy the folder to GAMES/PaperPlane/themes/ on the card and choose it in Settings > Appearance > Theme. The menu
prepares the theme for the screen the first time ("Preparing theme"). If the theme cannot be opened, the Theme row
says why and errors.txt in the theme's folder lists each problem.

Licence
CC0-1.0 (LICENSE.txt): theme.txt, the pictures, make_art.py and this file are free to copy, change and share,
with or without credit.
