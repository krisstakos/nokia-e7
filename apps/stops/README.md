# Stops

Public transport stops around you, with live departures. Nokia E7 (Symbian^3 /
Belle), Qt 4.7 C++, drawn entirely by the GPU (OpenGL ES 2).

    make sis APP=stops        # -> out/stops.sis
    apps/stops/tests/run.sh   # timetable + live parser against the feeds of now

* **Nearby**: the stops around you with the next departures. Pan the map to see
  another area; the round button brings you back.
* **Favourites**: tap the star of a stop. Sorted nearest first.
* **Search**: name (Latin letters find Cyrillic names) or stop number. Slide
  the keyboard out and just type; there is no on-screen one. Arrows and Enter
  pick a stop, Backspace goes back. Digits work without Fn too (QEPI = 1308).
* **A stop**: everything in the next 1 or 2 hours, filtered by line if you tap
  one, and the coming vehicles on the map. Green is live, white is timetable.

## Where things come from

| What | Source | On the phone |
|---|---|---|
| Timetable, stops | `bulgaria.trn` (Sofia GTFS + OSM stops of the rest of Bulgaria) | bundled |
| Live | Sofia's GTFS-realtime `vehicle-positions`, once a minute, in front only | in memory, 4 min |
| Position | GPS, plus Wi-Fi and cell through beaconDB | networks learnt in `places.dat` |
| Map | OpenStreetMap tiles, darkened on the phone | `tiles/`, up to 5000 |

Only Sofia publishes a timetable and live data; stops elsewhere show just their
lines. The metro has no live data. Everything but live works offline.

Data is in `E:\data\Stops` (`C:` without a mass memory). The newest `*.trn` there
or in S60Maps' `E:\data\S60Maps\transit` is used, so a new timetable can simply
be copied. Make one with `sources/s60-maps/tools/transit/extract_transit.py`, about
monthly: after a timetable change trip numbers no longer match and fewer
departures are live.

For tests: `fake-position.txt` (`lat lon accuracy`) in that folder replaces the
GPS.

## Code

`transit` timetable, `live` GTFS-realtime, `locator` + `gps` + `netscan` position,
`jobs` + `https` worker threads (mbedTLS of `apps/torrent`), `gfx` sprite atlas
and batching, `map` tiles, `ui` everything on the screen.
