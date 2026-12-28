# Reference swarm for testing E7 Torrent's engine: Transmission as seeder,
# plus a tiny HTTP + UDP tracker (tracker.py).
FROM alpine:3.20
RUN apk add --no-cache transmission-daemon transmission-cli transmission-remote transmission-extra python3
COPY tracker.py /tracker.py
COPY seed.sh /seed.sh
COPY leech.sh /leech.sh
COPY fake_igd.py /fake_igd.py
