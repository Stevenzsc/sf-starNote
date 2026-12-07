# StarNote (星记)

A journal app for [StarPhone Pro Max](https://www.nexusmods.com/starfield) in Starfield, in the spirit of Day One.
It is an SFSE plugin that adds a tile to the phone through the StarPhone App API (`include/StarPhoneAPI.h`).

## What an entry keeps

- real time and game date / game hours
- system, planet, place, coordinates and altitude (on a planet surface)
- the planet's weather: temperature, pressure, gravity
- the track the phone's Music app was playing
- an activity (exploring, combat, trading, piloting, ...) and the tracked quest
- tags and photos (phone camera and photo mode)
- a rich text body typed with the real keyboard and your IME (Chinese, Japanese, ...)

## Pages

Timeline (with search and "On this day"), Calendar (last 30 days, streak, days), Places (by planet, with a map of the
current planet), Tags and activities. Entries are saved per character in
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
| arrows, Home, End, PageUp, PageDown | move |

## Requirements

SFSE, StarPhone Pro Max with App API TextCapture (1.6.0 or newer).

## Build

Push to GitHub: Actions builds `StarNote.dll` (xmake, CommonLibSF submodule). Locally: `xmake config -y --mode=releasedbg && xmake build -y`.

License: GPL-3.0.
