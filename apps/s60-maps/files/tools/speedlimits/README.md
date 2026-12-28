# Offline speed limits

S60Maps shows the road's speed limit (and your speed) while navigating by car.
The limits come from OpenStreetMap (`maxspeed` tags) and are read from `.spl`
files on the phone; there is no network lookup.

## Make a file for your country

    pip install osmium
    python3 extract_speedlimits.py --list | grep -i germany   # find the region id
    python3 extract_speedlimits.py germany                    # -> germany.spl

or with Docker:

    docker run --rm -v "$PWD":/w -w /w python:3.12 \
        sh -c "pip -q install osmium && python3 extract_speedlimits.py bulgaria"

The OSM extract is downloaded from [Geofabrik](https://download.geofabrik.de)
into `osm-cache/` (a local `.osm.pbf` file or URL works too). Bulgaria: a
110 MB download, about a minute, a 4.5 MB `.spl` file. `--tagged-only` makes a
smaller file (2 MB) with only the roads that have a limit; then, on an untagged
road next to a tagged one, the tagged road's limit may be shown.

## Put it on the phone

Copy the `.spl` file(s) to `E:\data\S60Maps\speedlimits\` (or the folder in
Settings > Speed limits folder). All `*.spl` files there are used, so
neighbouring countries can be added side by side. New files are picked up when
navigation starts.

Settings > Speed limit sign / Speedometer turn the two displays on or off.

## Notes

- Roads without a `maxspeed` tag show no sign. Zone values such as
  `BG:urban` or `maxspeed:type=DE:rural` are turned into numbers with the table
  in the script (`ZONES`); add your country there if it is missing.
- Limits per direction (`maxspeed:forward` / `:backward`) follow the driving
  direction; `mph` limits show a US style sign and the speed in mph.
- Re-run the script now and then: OSM data keeps improving.
