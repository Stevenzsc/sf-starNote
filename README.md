# StarNote (星记)

A journal app for [StarPhone Pro Max](https://www.nexusmods.com/starfield) in Starfield, in the spirit of Day One.
It is an SFSE plugin that adds a tile to the phone through the StarPhone App API (`include/StarPhoneAPI.h`).

## What an entry keeps

- the in-game date and clock (and the real time)
- system, planet, place, coordinates and altitude (on a planet surface)
- the planet's weather: temperature, pressure, gravity
- the track the phone's Music app was playing
- an activity (exploring, combat, trading, piloting, ...) and the tracked quest
- tags and up to 3 photos (phone camera and photo mode), shown side by side
- a rich text body typed with the real keyboard and your IME (Chinese, Japanese, ...)

## Pages

Timeline (with search and "On this day"), Calendar (last 30 days, streak, months), Places (by planet), Activities and
Tags. Lists load a page of entries at a time ("Load more"). Photos are picked from a masonry grid like the Gallery's,
or taken right away: the camera comes back to the journal with the new photo in the entry.

Settings > App settings > StarNote: dates by the game calendar or real time, keep the music playing, photos in lists,
shortcut hints while writing, entries per list page. Entries are saved per character in
`Documents\My Games\Starfield\PhoneBank\<character>\apps\stevenzsc.starnote.json`.

## Editor keys

Typing goes to the journal only while the editor is open; the game gets no keyboard input meanwhile.

| Key | |
| --- | --- |
| Esc / Ctrl+S / controller B | done |
| Ctrl+B / U / D / H | bold / underline / strike / highlight |
| Ctrl+1 / Ctrl+2 | heading |
| Ctrl+L / Ctrl+T / Ctrl+Q | list / to-do / quote |
| Ctrl+Enter | tick a to-do |
| Ctrl+P | take a photo (back to writing afterwards) |
| Ctrl+E | details: activity, place, music, tags, photos |
| Shift + arrows, Home, End, PageUp, PageDown | select |
| Ctrl+A | select all |
| Ctrl+C / Ctrl+X / Ctrl+V | copy / cut / paste (the system clipboard; copies made here keep their styles) |
| Ctrl+Z / Ctrl+Y (Ctrl+Shift+Z) | undo / redo |

An entry holds up to 2,000 characters (one-line fields such as tags: 40); the count shows near the limit.
Paste takes plain text and StarNote's own rich text only, up to 256 KB on the clipboard. Characters the phone
cannot draw (emoji, control and invisible format characters) are left out.
| arrows, Home, End, PageUp, PageDown | move |

## Translations

Chinese and English are built in. Other languages are plain text files anyone can make and ship in their own mod:
`Data\SFSE\Plugins\StarNote\lang\<code>.tsv`, where `<code>` is the phone's language code (`ru`, `ja`, `de`, ...).
Start from `lang\TRANSLATE_starnote.txt` (every string, installed with StarNote): one line per string,
`Chinese source TAB translation TAB English`. An empty translation shows the English. `@date`, `@monthtitle` and
`@month1`..`@month12` set the calendar; `星记` is also the tile name. The file is read when the phone's language
changes, so restart the game or switch the language to see edits. When StarNote adds strings,
`py -I tools/lang_strings.py src lang/<code>.tsv` adds them to a translation and keeps the rest.

## Requirements

SFSE, StarPhone Pro Max 1.5.2 or newer.

## Build

Push to GitHub: Actions builds `StarNote.dll` (xmake, CommonLibSF submodule). Locally: `xmake config -y --mode=releasedbg && xmake build -y`.

License: GPL-3.0.
