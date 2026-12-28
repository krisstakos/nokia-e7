# Offline public transport

S60Maps shows public transport stops, their next departures and plans
journeys by public transport and walking (the "Transit" travel mode). The
timetables and stops come from `.trn` files on the phone, made by
`extract_transit.py`. The phone does not download bulk data. It fetches the
city's live vehicle positions (GTFS-realtime, about 70 KB for Sofia) every
30 seconds while a stop's card is open, and once when it plans a journey.

## Make the file

    pip install osmium
    python3 extract_transit.py bulgaria          # -> bulgaria.trn

or with Docker:

    docker run --rm -v "$PWD":/w -w /w python:3.12 \
        sh -c "pip -q install osmium && python3 extract_transit.py bulgaria"

The `bulgaria` preset reads:

- the Sofia GTFS timetable (sofiatraffic.bg; buses, trolleybuses, trams,
  metro), which includes live times;
- the stops of the rest of the country from OpenStreetMap (Geofabrik extract,
  cached in `osm-cache/`). These stops show the lines that call there but have
  no timetable.

Other inputs: `--gtfs FILE_OR_URL` (repeatable), `--rt URL` (the realtime
feed of the previous `--gtfs`: vehicle positions, or trip updates, which are
exact but about 15 times bigger), `--osm REGION_OR_PBF`, `-o OUT`.

For Bulgaria the file is about 3 MB with 10,000 stops. Run the script about
once a month; the card says "Timetable out of date" once the file's service
days run out.

## Put it on the phone

Copy the `.trn` file(s) to `E:\data\S60Maps\transit\` (or the folder in
Settings > Transit folder). Settings > Transit stops turns the stops on the
map on or off.

## On the phone

- Stops show from zoom 16; metro and train stations from zoom 13. Tap a stop
  to see its next departures (green: live).
- Directions > Transit plans the fastest journey from your position, using
  public transport and walks of up to 1 km. The planning runs on the phone
  (RAPTOR, up to 4 transfers), with the delays of the vehicles on the road
  when the live feed answers within a few seconds (the timetable otherwise).
